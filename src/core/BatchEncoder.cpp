#include "BatchEncoder.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <regex>
#include <set>

#include "Subprocess.h"
#include "Util.h"
#include "VideoSource.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#if defined(__linux__)
#include <sys/syscall.h>
#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE (1 << 0)
#endif
#endif
#endif

namespace tp {

// MARK: Options

const std::vector<std::string> &EncodeOptions::formatTitles() {
    static const std::vector<std::string> v = {"H.264 (MP4)", "HEVC / H.265 (MP4)", "AV1 (MP4)", "ProRes 422 HQ (MOV)",
                                               "PNG image sequence"};
    return v;
}
const std::vector<std::string> &EncodeOptions::encoderTitles() {
    static const std::vector<std::string> v = {"Software (best quality)", "Hardware (fast)"};
    return v;
}
const std::vector<std::string> &EncodeOptions::qualityTitles() {
    static const std::vector<std::string> v = {"Visually lossless", "High", "Standard", "Small file"};
    return v;
}
const std::vector<std::string> &EncodeOptions::keyframeTitles() {
    static const std::vector<std::string> v = {"Encoder default", "Every second", "Every frame (all-intra)"};
    return v;
}
const std::vector<std::string> &EncodeOptions::audioTitles() {
    static const std::vector<std::string> v = {"AAC 192 kb/s", "Copy original", "Remove"};
    return v;
}
const std::vector<int> &EncodeOptions::resolutions() {
    static const std::vector<int> v = {0, 2160, 1440, 1080, 720, 480};
    return v;
}
std::string EncodeOptions::resolutionTitle(int r) { return r == 0 ? "Original" : tp::format("%dp", r); }

std::string EncodeOptions::formatHint(EncodeFormat f) {
    switch (f) {
    case EncodeFormat::H264: return "Plays everywhere. 8-bit 4:2:0.";
    case EncodeFormat::HEVC: return "About half the size of H.264 at the same quality. Keeps 10-bit sources 10-bit.";
    case EncodeFormat::AV1: return "Smallest files; slower to decode on older devices. Keeps 10-bit.";
    case EncodeFormat::ProRes: return "Intra-only 4:2:2 10-bit for editing and analysis. Large files.";
    case EncodeFormat::PNG:
        return "One lossless PNG per frame (16-bit for >8-bit sources) in a folder per video, numbered like "
               "TPlayer's frame numbers.";
    }
    return {};
}

std::string EncodeOptions::fileExtension(EncodeFormat f) {
    switch (f) {
    case EncodeFormat::ProRes: return "mov";
    case EncodeFormat::PNG: return "";
    default: return "mp4";
    }
}

bool EncodeOptions::hasEncoderChoice(EncodeFormat f) {
    return (f == EncodeFormat::H264 || f == EncodeFormat::HEVC) && hardwareAvailable();
}

bool EncodeOptions::hasQuality(EncodeFormat f) {
    return f == EncodeFormat::H264 || f == EncodeFormat::HEVC || f == EncodeFormat::AV1;
}

bool EncodeOptions::hardwareAvailable() {
#if defined(__APPLE__) || defined(_WIN32)
    return true;
#else
    return false; // VA-API needs per-machine setup: software only
#endif
}

std::string EncodeOptions::hardwareDescription() {
#if defined(__APPLE__)
    return "Hardware uses the Mac's media engine (VideoToolbox): much faster, somewhat larger files.";
#elif defined(_WIN32)
    return "Hardware uses the GPU's encoder (Media Foundation): much faster, somewhat larger files.";
#else
    return "Software encoding (x264 / x265).";
#endif
}

static int pick(std::initializer_list<int> v, int i) { return *(v.begin() + std::clamp(i, 0, int(v.size()) - 1)); }

std::vector<std::string> EncodeOptions::ffmpegArguments(const std::string &output, int frameBase) const {
    const bool hw = hasEncoderChoice(format) && encoder == Encoder::Hardware;
    std::vector<std::string> a{"-map", "0:v:0"};
    auto add = [&a](std::initializer_list<std::string> v) { a.insert(a.end(), v); };
    if (hasAudio(format) && audio != Audio::None) add({"-map", "0:a:0?"});
    // Every frame, with its original timestamp: passthrough keeps all frames, the input time base keeps
    // variable frame rate timing exact (otherwise it is rounded to 1/fps).
    add({"-sn", "-dn", "-map_metadata", "0", "-fps_mode", "passthrough"});
    if (format != EncodeFormat::PNG) add({"-enc_time_base:v", "demux"});

    std::vector<std::string> filters;
    if (resolution > 0)
        filters.push_back(noUpscale ? tp::format("scale=-2:'trunc(min(%d,ih)/2)*2'", resolution)
                                    : tp::format("scale=-2:%d", resolution));
    switch (format) {
    case EncodeFormat::H264: filters.push_back(hw ? "format=nv12" : "format=yuv420p"); break;
    case EncodeFormat::HEVC: filters.push_back(hw ? "format=nv12|p010le" : "format=yuv420p|yuv420p10le"); break;
    case EncodeFormat::AV1: filters.push_back("format=yuv420p|yuv420p10le"); break;
    case EncodeFormat::ProRes: filters.push_back("format=yuv422p10le"); break;
    case EncodeFormat::PNG: break;
    }
    if (!filters.empty()) add({"-vf", join(filters, ",")});

    const int q = int(quality);
    auto num = [](int v) { return std::to_string(v); };
    switch (format) {
    case EncodeFormat::H264:
        if (hw) {
#if defined(__APPLE__)
            add({"-c:v", "h264_videotoolbox", "-q:v", num(pick({85, 70, 55, 40}, q)), "-profile:v", "high"});
#else
            add({"-c:v", "h264_mf", "-rate_control", "quality", "-quality", num(pick({95, 80, 65, 45}, q))});
#endif
        } else {
            add({"-c:v", "libx264", "-preset", "medium", "-crf", num(pick({14, 18, 23, 28}, q))});
        }
        break;
    case EncodeFormat::HEVC:
        if (hw) {
#if defined(__APPLE__)
            add({"-c:v", "hevc_videotoolbox", "-q:v", num(pick({85, 70, 55, 40}, q))});
#else
            add({"-c:v", "hevc_mf", "-rate_control", "quality", "-quality", num(pick({95, 80, 65, 45}, q))});
#endif
            add({"-tag:v", "hvc1"});
        } else {
            add({"-c:v", "libx265", "-preset", "fast", "-crf", num(pick({16, 22, 26, 30}, q)), "-tag:v", "hvc1",
                 "-x265-params", "log-level=error"});
        }
        break;
    case EncodeFormat::AV1: add({"-c:v", "libsvtav1", "-preset", "8", "-crf", num(pick({20, 28, 35, 42}, q))}); break;
    case EncodeFormat::ProRes: add({"-c:v", "prores_ks", "-profile:v", "3", "-vendor", "apl0"}); break;
    case EncodeFormat::PNG: add({"-c:v", "png", "-start_number", num(frameBase), "-f", "image2"}); break;
    }
    if (hasKeyframes(format)) {
        if (keyframes == Keyframes::Second) add({"-force_key_frames", "expr:gte(t,n_forced*1)"});
        else if (keyframes == Keyframes::EveryFrame) add({"-g", "1"});
    }
    if (hasAudio(format)) {
        if (audio == Audio::AAC) add({"-c:a", "aac", "-b:a", "192k"});
        else if (audio == Audio::Copy) add({"-c:a", "copy"});
        else add({"-an"});
    }
    if (format != EncodeFormat::PNG) add({"-movflags", "+faststart"});
    a.push_back(output);
    return a;
}

// MARK: Files

namespace BatchEncoder {

bool isVideo(const std::string &path) { return isVideoFile(path); }

std::string ffmpegPath() {
    std::string dir = executableDirectory();
#if defined(_WIN32)
    std::vector<std::string> candidates{pathString(u8path(dir) / "ffmpeg.exe")};
#else
    std::vector<std::string> candidates{pathString(u8path(dir) / "ffmpeg")};
#endif
#if defined(__APPLE__)
    candidates.push_back("/opt/homebrew/bin/ffmpeg");
    candidates.push_back("/usr/local/bin/ffmpeg");
#endif
    for (const std::string &c : candidates)
        if (isExecutableFile(c)) return c;
    return findExecutable("ffmpeg");
}

std::vector<std::string> inputs(const std::vector<std::string> &selection, const std::string &output, bool recursive,
                                std::vector<std::string> &errors) {
    const std::string destination = output.empty() ? std::string() : canonicalPath(output);
    std::vector<std::string> files;
    std::set<std::string> seen;
    auto add = [&](const std::string &f) {
        if (seen.insert(canonicalPath(f)).second) files.push_back(f);
    };
    for (const std::string &item : selection) {
        std::error_code ec;
        fs::path p = u8path(item);
        fs::file_status st = fs::status(p, ec);
        if (ec || !fs::exists(st)) {
            errors.push_back(item + " \xE2\x80\x94 cannot read");
            continue;
        }
        if (!fs::is_directory(st)) {
            if (fs::is_regular_file(st) && isVideo(item)) add(item);
            else errors.push_back(item + " \xE2\x80\x94 not a video file");
            continue;
        }
        if (isPackageDirectory(item)) {
            errors.push_back(item + " \xE2\x80\x94 packages are not scanned");
            continue;
        }
        // Walk the folder; hidden entries, packages, symlinked folders and the output folder are skipped.
        std::vector<fs::path> stack{fs::absolute(p, ec)};
        while (!stack.empty()) {
            fs::path d = stack.back();
            stack.pop_back();
            std::error_code e2;
            for (auto it = fs::directory_iterator(d, e2); !e2 && it != fs::directory_iterator(); it.increment(e2)) {
                std::string ep = pathString(it->path());
                if (isHiddenFile(ep)) continue;
                std::error_code e3;
                if (it->is_directory(e3)) {
                    if (!recursive || it->is_symlink(e3) || isPackageDirectory(ep) || canonicalPath(ep) == destination)
                        continue;
                    stack.push_back(it->path());
                } else if (it->is_regular_file(e3) && isVideo(ep)) {
                    add(ep);
                }
            }
            if (e2) errors.push_back(pathString(d) + " \xE2\x80\x94 " + e2.message());
        }
    }
    std::sort(files.begin(), files.end(), [](const std::string &a, const std::string &b) { return naturalCompare(a, b) < 0; });
    return files;
}

/// Renames without replacing: 1 done, 0 the destination exists, -1 other error.
static int renameExclusive(const std::string &from, const std::string &to, std::string *error) {
#if defined(_WIN32)
    if (MoveFileExW(u8path(from).c_str(), u8path(to).c_str(), MOVEFILE_COPY_ALLOWED)) return 1;
    DWORD e = GetLastError();
    if (e == ERROR_ALREADY_EXISTS || e == ERROR_FILE_EXISTS) return 0;
    if (error) *error = format("move failed (error %lu)", e);
    return -1;
#else
    int r;
#if defined(__APPLE__)
    r = renamex_np(from.c_str(), to.c_str(), RENAME_EXCL);
#else
    r = int(syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE));
#endif
    if (r == 0) return 1;
    if (errno == EEXIST) return 0;
    if (errno == ENOTSUP || errno == EINVAL || errno == ENOSYS) {
        // Volumes without exclusive rename: check, then move.
        if (fileExists(to)) return 0;
        if (::rename(from.c_str(), to.c_str()) == 0) return 1;
    }
    if (error) *error = strerror(errno);
    return -1;
#endif
}

std::string moveToAvailable(const std::string &item, const std::string &dst, std::string *error) {
    fs::path d = u8path(dst);
    std::string stem = pathString(d.stem()), ext = pathString(d.extension());
    if (isDirectory(item)) { // folders: "name frames (2)"
        stem = pathString(d.filename());
        ext.clear();
    }
    std::string next = dst;
    for (int n = 1; n < 10000;) {
        int r = renameExclusive(item, next, error);
        if (r == 1) return next;
        if (r < 0) return {};
        n++;
        next = pathString(d.parent_path() / u8path(format("%s (%d)%s", stem.c_str(), n, ext.c_str())));
    }
    if (error) *error = "no free name";
    return {};
}

} // namespace BatchEncoder

// MARK: Job

BatchEncodeJob::BatchEncodeJob(std::vector<std::string> selection, std::string output, EncodeOptions options,
                               std::string ffmpeg, int frameBase)
    : selection_(std::move(selection)), output_(std::move(output)), options_(options), ffmpeg_(std::move(ffmpeg)),
      frameBase_(frameBase) {}

BatchEncodeJob::~BatchEncodeJob() {
    cancel();
    if (thread_.joinable()) thread_.join();
}

void BatchEncodeJob::start() {
    running_ = true;
    thread_ = std::thread([this] {
        EncodeReport rep = run();
        if (onFinish) onFinish(rep);
        running_ = false;
    });
}

void BatchEncodeJob::cancel() {
    cancelled_ = true;
    std::lock_guard<std::mutex> g(processLock_);
    if (process_) process_->terminate();
}

void BatchEncodeJob::waitUntilStopped(double seconds) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (running_ && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

EncodeReport BatchEncodeJob::run() {
    EncodeReport rep;
    std::vector<std::string> files = BatchEncoder::inputs(selection_, output_, options_.includeSubfolders, rep.errors);
    if (files.empty()) return rep;
    fs::path out = u8path(output_);
    fs::path stage = out / u8path(".TPlayer-" + randomHex(16));
    std::error_code ec;
    if (!fs::create_directory(stage, ec)) {
        rep.errors.push_back(output_ + " \xE2\x80\x94 " + (ec ? ec.message() : std::string("cannot write here")));
        return rep;
    }
    for (int i = 0; i < int(files.size()); i++) {
        if (cancelled_) {
            rep.cancelled = true;
            break;
        }
        const std::string &input = files[size_t(i)];
        const std::string name = fileStem(input);
        if (onProgress) onProgress({i, int(files.size()), fileName(input), 0, {}});
        fs::path item = stage / std::to_string(i);
        fs::create_directory(item, ec);
        fs::path result;
        std::string target;
        if (options_.format == EncodeFormat::PNG) {
            result = item / u8path(name + " frames");
            fs::create_directory(result, ec);
            target = pathString(result / u8path(name + "_%06d.png"));
        } else {
            result = item / u8path(name + "." + EncodeOptions::fileExtension(options_.format));
            target = pathString(result);
        }
        std::string err;
        bool ok = encode(input, target, i, int(files.size()), &err);
        if (cancelled_) {
            fs::remove_all(item, ec);
            rep.cancelled = true;
            break;
        }
        if (ok) {
            std::string moved = BatchEncoder::moveToAvailable(pathString(result), pathString(out / result.filename()), &err);
            if (!moved.empty()) {
                rep.outputs.push_back(moved);
                rep.written++;
            } else {
                rep.errors.push_back(input + " \xE2\x80\x94 " + err);
            }
        } else {
            rep.errors.push_back(input + " \xE2\x80\x94 " + err);
        }
        fs::remove_all(item, ec);
    }
    fs::remove_all(stage, ec);
    return rep;
}

bool BatchEncodeJob::encode(const std::string &input, const std::string &target, int index, int count, std::string *error) {
    std::vector<std::string> args{"-hide_banner", "-nostdin", "-nostats", "-progress", "pipe:1", "-i", input};
    for (auto &a : options_.ffmpegArguments(target, frameBase_)) args.push_back(a);
    const std::string name = fileName(input);

    std::mutex m;
    std::optional<double> duration;
    std::vector<std::string> tail;
    std::string errPartial, outPartial;
    std::map<std::string, std::string> block;
    static const std::regex durationRe(R"(Duration: (\d+):(\d+):(\d+(?:\.\d+)?))");
    static const std::regex prefixRe(R"(^\[[^\]]*\]\s*)");

    auto consumeErr = [&](const std::string &data) {
        std::lock_guard<std::mutex> g(m);
        errPartial += data;
        std::vector<std::string> lines = split(errPartial, '\n');
        errPartial = lines.back();
        lines.pop_back();
        for (std::string line : lines) {
            line = trim(line);
            if (line.empty()) continue;
            if (!duration) {
                std::smatch mm;
                if (std::regex_search(line, mm, durationRe))
                    duration = std::stod(mm[1]) * 3600 + std::stod(mm[2]) * 60 + std::stod(mm[3]);
            }
            if (startsWith(line, "Svt[")) continue;
            // "[in#0 @ 0x7cf7018140] Error opening input: ..." -> "Error opening input: ..."
            std::string clean = std::regex_replace(line, prefixRe, "");
            if (!tail.empty() && tail.back() == clean) continue;
            tail.push_back(clean);
            if (tail.size() > 40) tail.erase(tail.begin());
        }
    };
    auto consumeOut = [&](const std::string &data) {
        std::vector<Progress> updates;
        {
            std::lock_guard<std::mutex> g(m);
            outPartial += data;
            std::vector<std::string> lines = split(outPartial, '\n');
            outPartial = lines.back();
            lines.pop_back();
            for (std::string line : lines) {
                line = trim(line);
                size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                std::string k = line.substr(0, eq), v = line.substr(eq + 1);
                block[k] = v;
                if (k == "progress") {
                    double frac = -1;
                    char *end = nullptr;
                    const std::string &us = block["out_time_us"];
                    double t = std::strtod(us.c_str(), &end) / 1e6;
                    if (end && end != us.c_str() && duration && *duration > 0) frac = std::clamp(t / *duration, 0.0, 1.0);
                    std::string speed = trim(block["speed"]);
                    updates.push_back({index, count, name, frac, speed == "N/A" ? std::string() : speed});
                }
            }
        }
        if (onProgress)
            for (auto &u : updates) onProgress(u);
    };

    Process p;
    p.onStdout = [&](const char *d, size_t n) { consumeOut(std::string(d, n)); };
    p.onStderr = [&](const char *d, size_t n) { consumeErr(std::string(d, n)); };
    {
        std::lock_guard<std::mutex> g(processLock_);
        if (cancelled_) return false;
        if (!p.start(ffmpeg_, args, error)) return false;
        process_ = &p;
    }
    int code = p.wait();
    {
        std::lock_guard<std::mutex> g(processLock_);
        process_ = nullptr;
    }
    consumeErr("\n");
    if (cancelled_) return false;
    if (code != 0) {
        std::lock_guard<std::mutex> g(m);
        std::vector<std::string> last(tail.end() - std::min<ptrdiff_t>(3, ptrdiff_t(tail.size())), tail.end());
        *error = last.empty() ? format("ffmpeg failed (exit %d)", code) : join(last, " / ");
        return false;
    }
    return true;
}

} // namespace tp
