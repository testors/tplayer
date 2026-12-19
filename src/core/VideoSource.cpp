#include "VideoSource.h"

#include <algorithm>
#include <chrono>

#include "Subtitles.h"
#include "Util.h"

#if defined(__APPLE__)
#define __ASSERT_MACROS_DEFINE_VERSIONS_WITHOUT_UNDERSCORES 0 // no check() / verify() macros
#include <CoreServices/CoreServices.h>
#endif

namespace tp {

const std::vector<std::string> &videoFileExtensions() {
    static const std::vector<std::string> e = {
        "mp4", "m4v", "mov", "qt",  "mkv", "mk3d", "webm", "avi", "ts",  "m2ts", "mts", "mxf", "flv",  "wmv", "asf",
        "mpg", "mpeg", "m2v", "vob", "3gp", "3g2",  "ogv",  "dv",  "y4m", "ivf",  "h264", "264", "h265", "265", "hevc",
        // Less common containers and raw streams FFmpeg reads.
        "rmvb", "rm", "divx", "xvid", "f4v", "ogm", "m1v", "mpv", "mpe", "m2p", "mod", "tod", "m2t", "trp", "3gpp",
        "amv", "evo", "vro", "nsv", "nut", "wtv", "dvr-ms"};
    return e;
}

/// macOS: any other extension the system knows as a movie type (public.movie).
static bool isMovieType(const std::string &ext) {
#if defined(__APPLE__)
    if (ext.empty()) return false;
    CFStringRef tag = CFStringCreateWithCString(nullptr, ext.c_str(), kCFStringEncodingUTF8);
    if (!tag) return false;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    CFStringRef uti = UTTypeCreatePreferredIdentifierForTag(kUTTagClassFilenameExtension, tag, nullptr);
    bool movie = uti && UTTypeConformsTo(uti, kUTTypeMovie);
#pragma clang diagnostic pop
    if (uti) CFRelease(uti);
    CFRelease(tag);
    return movie;
#else
    (void)ext;
    return false;
#endif
}

bool isVideoFile(const std::string &path) {
    const auto &e = videoFileExtensions();
    std::string ext = fileExtension(path);
    return std::find(e.begin(), e.end(), ext) != e.end() || isMovieType(ext);
}

namespace {
double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

struct ScanBox {
    const VideoSource::ScanProgress *fn;
    bool partials;
    int tbNum, tbDen;
    std::optional<double> frameRate;
    bool cancelled = false;
    double nextPartial = 0;
    int published = 0; // frames in the last partial index
};

int scanThunk(void *ctx, double frac, const VDPacketInfo *packets, int64_t count) {
    auto *box = static_cast<ScanBox *>(ctx);
    if (!box->fn || !*box->fn) return 0;
    std::shared_ptr<const MediaIndex> partial;
    if (box->partials && frac < 1 && seconds() >= box->nextPartial) {
        int64_t limit = MediaIndex::stableLimit(packets, count);
        if (limit != kNoPts) {
            double t0 = seconds();
            auto idx = std::make_shared<const MediaIndex>(packets, count, box->tbNum, box->tbDen, box->frameRate, limit);
            double t1 = seconds();
            if (idx->count() > box->published) {
                box->published = idx->count();
                partial = std::move(idx);
            }
            // Each one is built from scratch: keep that to about a tenth of the scan.
            box->nextPartial = t1 + std::max(0.25, (t1 - t0) * 10);
        }
    }
    if ((*box->fn)(frac, std::move(partial))) box->cancelled = true;
    return box->cancelled ? 1 : 0;
}
} // namespace

void VideoSource::open(bool allowHardware) {
    char err[512] = {0};
    VDDecoder *dec = vd_open_ex(path.c_str(), allowHardware ? 1 : 0, err, sizeof err);
    if (!dec) throw VideoError(VideoError::Open, std::string("Cannot open video: ") + err);
    VDStreamInfo si;
    vd_get_info(dec, &si);
    char desc[256] = {0};
    vd_decoder_description(dec, desc, sizeof desc);

    streamIndex_ = si.stream_index;
    info.width = si.width;
    info.height = si.height;
    info.sampleAspect = si.sar_num > 0 && si.sar_den > 0 ? double(si.sar_num) / double(si.sar_den) : 1;
    info.timeBaseNum = si.tb_num;
    info.timeBaseDen = si.tb_den;
    if (si.fr_num > 0 && si.fr_den > 0) info.frameRate = double(si.fr_num) / double(si.fr_den);
    info.codecName = si.codec_name;
    info.codecLongName = si.codec_long_name;
    info.formatName = si.format_name;
    info.pixelFormat = si.pix_fmt;
    info.colorDescription = si.color_desc;
    info.decoderDescription = desc;
    info.bitRate = si.bit_rate;
    info.fileSize = si.file_size;
    info.headerFrameCount = si.nb_frames;
    // (An unknown duration is negative: VD_NOPTS.)
    if (si.duration > 0 && si.tb_den > 0) info.headerDuration = double(si.duration) * double(si.tb_num) / double(si.tb_den);
    else if (si.format_duration_us > 0) info.headerDuration = double(si.format_duration_us) / 1e6;
    if (si.format_start_us != kNoPts) info.containerStartTime = double(si.format_start_us) / 1e6;
    decoder = dec;
}

VideoSource::VideoSource(const std::string &p, Deferred, bool allowHardware) : path(p) { open(allowHardware); }

VideoSource::VideoSource(const std::string &p, const std::function<bool(double)> &progress, bool allowHardware) : path(p) {
    open(allowHardware);
    try {
        ScanProgress fn;
        if (progress) fn = [&progress](double f, const std::shared_ptr<const MediaIndex> &) { return progress(f); };
        ScanResult r = scan(fn);
        index = std::move(r.index);
        subtitles = std::move(r.subtitles);
    } catch (...) {
        vd_close(decoder);
        throw;
    }
}

VideoSource::ScanResult VideoSource::scan(const ScanProgress &progress, bool partials) const {
    ScanBox box{&progress, partials, info.timeBaseNum, info.timeBaseDen, info.frameRate};
    VDPacketInfo *packets = nullptr;
    int64_t count = 0;
    VDSubSource *subs = nullptr;
    int r = vd_scan_packets_ex(path.c_str(), streamIndex_, &packets, &count, &subs, scanThunk, &box);
    if (r < 0) {
        if (box.cancelled) throw VideoError(VideoError::Cancelled, "Cancelled");
        char e[256] = {0};
        vd_error_string(r, e, sizeof e);
        throw VideoError(VideoError::Scan, std::string("Cannot index video: ") + e);
    }
    ScanResult out;
    out.index = std::make_shared<const MediaIndex>(packets, count, info.timeBaseNum, info.timeBaseDen, info.frameRate);
    vd_free(packets);
    if (subs) out.subtitles = std::make_shared<SubtitleSource>(subs, std::string());
    if (out.index->count() == 0) throw VideoError(VideoError::Scan, "Cannot index video: no frames");
    return out;
}

VideoSource::~VideoSource() { vd_close(decoder); }

} // namespace tp
