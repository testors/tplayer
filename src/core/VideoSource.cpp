#include "VideoSource.h"

#include <algorithm>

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
struct ProgressBox {
    const std::function<bool(double)> *fn;
    bool cancelled = false;
};

int progressThunk(void *ctx, double frac) {
    auto *box = static_cast<ProgressBox *>(ctx);
    if (box->fn && *box->fn && (*box->fn)(frac)) box->cancelled = true;
    return box->cancelled ? 1 : 0;
}
} // namespace

VideoSource::VideoSource(const std::string &p, const std::function<bool(double)> &progress, bool allowHardware) : path(p) {
    char err[512] = {0};
    VDDecoder *dec = vd_open_ex(p.c_str(), allowHardware ? 1 : 0, err, sizeof err);
    if (!dec) throw VideoError(VideoError::Open, std::string("Cannot open video: ") + err);
    VDStreamInfo si;
    vd_get_info(dec, &si);
    char desc[256] = {0};
    vd_decoder_description(dec, desc, sizeof desc);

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
    if (si.format_start_us != kNoPts) info.containerStartTime = double(si.format_start_us) / 1e6;

    ProgressBox box{&progress};
    VDPacketInfo *packets = nullptr;
    int64_t count = 0;
    VDSubSource *subs = nullptr;
    int r = vd_scan_packets_ex(p.c_str(), si.stream_index, &packets, &count, &subs, progressThunk, &box);
    if (r < 0) {
        vd_close(dec);
        if (box.cancelled) throw VideoError(VideoError::Cancelled, "Cancelled");
        char e[256] = {0};
        vd_error_string(r, e, sizeof e);
        throw VideoError(VideoError::Scan, std::string("Cannot index video: ") + e);
    }
    index = std::make_unique<MediaIndex>(packets, count, si.tb_num, si.tb_den, info.frameRate);
    vd_free(packets);
    if (subs) subtitles = std::make_shared<SubtitleSource>(subs, std::string());
    if (index->count() == 0) {
        vd_close(dec);
        throw VideoError(VideoError::Scan, "Cannot index video: no frames");
    }
    decoder = dec;
}

VideoSource::~VideoSource() { vd_close(decoder); }

} // namespace tp
