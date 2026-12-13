// tplayer-verify --encode --out DIR [--presets h264,hevc,...] [--robustness] VIDEO...
// Runs the batch encoder (the same code as Encode Videos) with several presets and checks every
// result: frame count and frame timestamps equal to the source, and — for test pattern videos at the
// same size — that output frame N carries the same burned-in frame number as source frame N.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "core/BatchEncoder.h"
#include "core/Frame.h"
#include "core/FrameExport.h"
#include "core/Util.h"
#include "core/VideoSource.h"

using namespace tp;

std::optional<int> barcodeOf(const VDImage &img);

/// Burned-in frame number of every frame of a video, by frame number.
static std::vector<std::optional<int>> frameCodes(const std::string &path, const MediaIndex &idx) {
    std::vector<std::optional<int>> codes(static_cast<size_t>(idx.count()));
    char err[256];
    VDDecoder *d = vd_open(path.c_str(), err, sizeof err);
    if (!d) return codes;
    const SeekPoint sp0 = idx.seekPoints[0];
    vd_seek_keyframe(d, sp0.pts, sp0.dts);
    FrameMapper m(idx);
    for (;;) {
        VDFrameInfo info;
        VDImage *img = nullptr;
        if (vd_decode_next(d, &info, &img) <= 0) break;
        if (!img) continue;
        if (info.pts >= sp0.pts)
            if (auto k = m.map(info.pts, info.pos)) codes[size_t(*k)] = barcodeOf(*img);
        vd_image_free(img);
    }
    vd_close(d);
    return codes;
}

/// Burned-in frame number of a PNG file (decoded with the same FFmpeg layer: one picture).
static std::optional<int> pngCode(const std::string &file) {
    char err[256];
    VDDecoder *d = vd_open(file.c_str(), err, sizeof err);
    if (!d) return std::nullopt;
    std::optional<int> code;
    for (;;) {
        VDFrameInfo info;
        VDImage *img = nullptr;
        if (vd_decode_next(d, &info, &img) <= 0) break;
        if (!img) continue;
        code = barcodeOf(*img);
        vd_image_free(img);
        break;
    }
    vd_close(d);
    return code;
}

/// Names of the entries of a directory (hidden ones included), sorted.
static std::vector<std::string> entries(const std::string &dir) {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(u8path(dir), ec), end; !ec && it != end; it.increment(ec))
        names.push_back(pathString(it->path().filename()));
    std::sort(names.begin(), names.end());
    return names;
}

static std::string childPath(const std::string &dir, const std::string &name) {
    return pathString(u8path(dir) / u8path(name));
}

static void makePath(const std::string &dir) {
    std::error_code ec;
    fs::create_directories(u8path(dir), ec);
}

/// Runs one batch job to the end; cancels it after `cancelAfter` seconds when that is >= 0.
static EncodeReport runJob(const std::string &input, const std::string &dir, const EncodeOptions &o,
                           const std::string &ffmpeg, double cancelAfter = -1) {
    // Declared before the job so they outlive its thread (the job's destructor joins it).
    std::mutex m;
    EncodeReport report;
    std::atomic<bool> done{false};
    BatchEncodeJob job({input}, dir, o, ffmpeg, 0);
    // Called on the job's thread (set our own flag: isRunning() turns false before onFinish runs).
    job.onFinish = [&](const EncodeReport &r) {
        std::lock_guard<std::mutex> g(m);
        report = r;
        done = true;
    };
    job.start();
    auto t0 = std::chrono::steady_clock::now();
    bool cancelled = false;
    while (!done) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (cancelAfter >= 0 && !cancelled && el > cancelAfter) {
            job.cancel();
            cancelled = true;
        }
    }
    std::lock_guard<std::mutex> g(m);
    return report;
}

/// Name clashes never overwrite, Stop leaves nothing behind, ffmpeg errors are reported readably.
static int robustnessCheck(const std::string &input, const std::string &outDir, const std::string &ffmpeg) {
    int failures = 0;
    std::string dir = childPath(outDir, "robustness");
    std::error_code ec;
    fs::remove_all(u8path(dir), ec);
    makePath(dir);
    EncodeOptions o;
    o.format = EncodeFormat::H264;
    if (EncodeOptions::hardwareAvailable()) o.encoder = EncodeOptions::Encoder::Hardware;
    auto r1 = runJob(input, dir, o, ffmpeg), r2 = runJob(input, dir, o, ffmpeg);
    std::vector<std::string> names;
    for (auto *r : {&r1, &r2})
        if (!r->outputs.empty()) names.push_back(fileName(r->outputs[0]));
    std::string stem = fileStem(input);
    bool okNames = names == std::vector<std::string>{stem + ".mp4", stem + " (2).mp4"};
    printf("  same name twice   -> %s%s\n", join(names, ", ").c_str(), okNames ? "" : "  <-- FAIL");
    if (!okNames) failures++;
    EncodeOptions slow;
    slow.format = EncodeFormat::HEVC;
    slow.keyframes = EncodeOptions::Keyframes::EveryFrame;
    auto r3 = runJob(input, dir, slow, ffmpeg, 0.7);
    std::vector<std::string> left = entries(dir);
    std::vector<std::string> sortedNames = names;
    std::sort(sortedNames.begin(), sortedNames.end());
    bool okCancel = r3.cancelled && r3.outputs.empty() && left == sortedNames;
    printf("  stop after 0.7 s  -> cancelled %d, outputs %lld, folder [%s]%s\n", int(r3.cancelled),
           (long long)r3.outputs.size(), join(left, ", ").c_str(), okCancel ? "" : "  <-- FAIL");
    if (!okCancel) failures++;
    EncodeOptions bad;
    bad.format = EncodeFormat::H264;
    bad.audio = EncodeOptions::Audio::Copy;
    bad.resolution = 480;
    // Information only: whether the source's audio can be copied into MP4 as it is.
    auto r4 = runJob(input, dir, bad, ffmpeg);
    printf("  audio copy        -> written %d, errors: %s\n", r4.written,
           r4.errors.empty() ? "none" : r4.errors[0].c_str());
    std::string broken = childPath(dir, "broken.mp4");
    writeFile(broken, std::vector<uint8_t>(4096, 0x5A), nullptr);
    std::string errDir = childPath(dir, "errors");
    makePath(errDir);
    auto r5 = runJob(broken, errDir, bad, ffmpeg);
    bool okErr = r5.written == 0 && r5.errors.size() == 1 && entries(errDir).empty();
    printf("  broken input      -> %s%s\n", r5.errors.empty() ? "no error" : r5.errors[0].c_str(),
           okErr ? "" : "  <-- FAIL");
    if (!okErr) failures++;
    return failures;
}

int encodeCheck(std::vector<std::string> args) {
    std::string outDir;
    std::vector<std::string> wanted, inputs;
    bool robustness = false;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string &a = args[i];
        bool hasValue = i + 1 < args.size();
        if (a == "--robustness") robustness = true;
        else if (a == "--out" && hasValue) outDir = args[++i];
        else if (a == "--presets" && hasValue) wanted = split(args[++i], ',');
        else inputs.push_back(a);
    }
    if (outDir.empty() || inputs.empty()) {
        printf("usage: tplayer-verify --encode --out DIR [--presets a,b] [--robustness] VIDEO...\n");
        return 2;
    }
    std::string ffmpeg = BatchEncoder::ffmpegPath();
    if (ffmpeg.empty()) {
        printf("ffmpeg not found\n");
        return 1;
    }
    printf("ffmpeg: %s\n", ffmpeg.c_str());
    auto preset = [](EncodeFormat f, auto change) {
        EncodeOptions o;
        o.format = f;
        change(o);
        return o;
    };
    auto none = [](EncodeOptions &) {};
    std::vector<std::pair<std::string, EncodeOptions>> presets = {
        {"h264", preset(EncodeFormat::H264, none)},
        {"h264-intra-720", preset(EncodeFormat::H264,
                                  [](EncodeOptions &o) {
                                      o.keyframes = EncodeOptions::Keyframes::EveryFrame;
                                      o.resolution = 720;
                                  })},
        {"hevc", preset(EncodeFormat::HEVC, none)},
        {"av1", preset(EncodeFormat::AV1, none)},
        {"prores", preset(EncodeFormat::ProRes, none)},
        {"png", preset(EncodeFormat::PNG, none)},
    };
    if (EncodeOptions::hardwareAvailable()) {
        auto hw = [](EncodeOptions &o) { o.encoder = EncodeOptions::Encoder::Hardware; };
        presets.insert(presets.begin() + 1, {"h264-hw", preset(EncodeFormat::H264, hw)});
        presets.insert(presets.begin() + 4, {"hevc-hw", preset(EncodeFormat::HEVC, hw)});
    }
    int failures = 0;
    for (const std::string &path : inputs) {
        std::unique_ptr<VideoSource> src;
        try {
            src = std::make_unique<VideoSource>(path);
        } catch (const std::exception &e) {
            printf("cannot open %s: %s\n", path.c_str(), e.what());
            failures++;
            continue;
        }
        auto srcCodes = frameCodes(path, *src->index);
        int coded = int(std::count_if(srcCodes.begin(), srcCodes.end(), [](auto &c) { return c.has_value(); }));
        printf("== %s: %d frames, %dx%d, barcodes %d\n", fileName(path).c_str(), src->index->count(), src->info.width,
               src->info.height, coded);
        const int n = src->index->count();
        for (auto &[name, opts] : presets) {
            if (!wanted.empty() && std::find(wanted.begin(), wanted.end(), name) == wanted.end()) continue;
            std::string dir = childPath(outDir, name);
            makePath(dir);
            double t0 = monotonicSeconds();
            EncodeReport report = runJob(path, dir, opts, ffmpeg);
            double secs = monotonicSeconds() - t0;
            const std::string padded = format("%-15s", name.c_str());
            if (report.written != 1 || report.outputs.empty()) {
                printf("  %s FAILED %s\n", padded.c_str(), join(report.errors, "; ").c_str());
                failures++;
                continue;
            }
            std::string out = report.outputs[0];
            std::string line = "  " + padded + format(" %6.1fs  ", secs);
            bool ok = true;
            if (opts.format == EncodeFormat::PNG) {
                int files = 0;
                for (const std::string &f : entries(out))
                    if (endsWith(toLower(f), ".png") && !isDirectory(childPath(out, f))) files++;
                line += format("%d PNGs", files);
                if (files != n) {
                    ok = false;
                    line += format(" (expected %d)", n);
                }
                // Sample a few: file number k (the encoder numbers them from frame 0) must show the
                // source's frame k.
                auto codeText = [](const std::optional<int> &c) { return c ? std::to_string(*c) : std::string("-"); };
                for (int k : {0, n / 2, n - 1}) {
                    if (coded == 0) break;
                    auto c = pngCode(childPath(out, format("%s_%06d.png", fileStem(path).c_str(), k)));
                    if (c != srcCodes[size_t(k)]) {
                        ok = false;
                        line += format(" frame %d: %s ≠ %s", k, codeText(c).c_str(),
                                       codeText(srcCodes[size_t(k)]).c_str());
                    }
                }
            } else {
                std::unique_ptr<VideoSource> enc;
                try {
                    enc = std::make_unique<VideoSource>(out);
                } catch (const std::exception &e) {
                    printf("%scannot open output: %s\n", line.c_str(), e.what());
                    failures++;
                    continue;
                }
                const MediaIndex &a = *src->index, &b = *enc->index;
                std::error_code ec;
                auto size = fs::file_size(u8path(out), ec);
                line += format("%s %dx%d %s  %d frames  keys %zu  %llu MB", enc->info.codecName.c_str(),
                               enc->info.width, enc->info.height, enc->info.pixelFormat.c_str(), b.count(),
                               b.keyframes.size(), ec ? 0ULL : (unsigned long long)size / 1000000);
                if (b.count() != a.count()) {
                    ok = false;
                    line += format("  (expected %d frames)", a.count());
                } else {
                    // Same presentation times (relative to the first frame) as the source.
                    double drift = 0;
                    for (int i = 0; i < b.count(); i++) drift = std::max(drift, std::fabs(b.time(i) - a.time(i)));
                    line += format("  max time diff %.3f ms", drift * 1000);
                    if (drift > 0.001) ok = false;
                }
                if (coded > 0 && enc->info.width == src->info.width && enc->info.height == src->info.height) {
                    auto codes = frameCodes(out, b);
                    int bad = 0;
                    for (size_t i = 0; i < std::min(codes.size(), srcCodes.size()); i++) bad += codes[i] != srcCodes[i];
                    line += bad == 0 ? std::string("  barcodes match") : format("  %d barcode mismatches", bad);
                    if (bad > 0) ok = false;
                }
                if (opts.keyframes == EncodeOptions::Keyframes::EveryFrame && int(b.keyframes.size()) != b.count()) {
                    ok = false;
                    line += "  (not all-intra)";
                }
            }
            printf("%s%s\n", line.c_str(), ok ? "" : "  <-- FAIL");
            if (!ok) failures++;
        }
    }
    if (robustness) failures += robustnessCheck(inputs[0], outDir, ffmpeg);
    if (failures == 0) printf("encode OK\n");
    else printf("%d problem(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
