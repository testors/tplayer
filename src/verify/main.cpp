// tplayer-verify: correctness + latency check for the decode engine.
//
//  1. Decodes the whole file sequentially (ground truth) and hashes every frame. If the test pattern
//     barcode (16 x 32px blocks, top-left) is present, also checks frame number == burned-in number
//     (+ a constant offset for trimmed files).
//  2. Drives DecodeEngine like a user would (step backwards through the file, random jumps, step
//     forwards) and compares every delivered frame against the ground truth.
//  3. Optionally (--naive STEPS) measures the naive approach: seek to the keyframe and decode up to the
//     target frame for every backward step.
//
// The "digest" line (a hash over all frame hashes) is the same on every platform when every frame
// number gives the very same picture (compare runs on macOS, Linux and Windows).
//
// Standard C++ only (no UI toolkit): the other modes live in EncodeCheck.cpp, OtherChecks.cpp and
// SubtitleCheck.cpp.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <shellapi.h>
#endif

#include "core/DecodeEngine.h"
#include "core/Frame.h"
#include "core/Util.h"
#include "core/VideoSource.h"

using namespace tp;

using Args = std::vector<std::string>;

int encodeCheck(Args args);
int audioCheck(Args args);
int audioDeepCheck(Args args);
int changeCheck(Args args);
int subtitleCheck(Args args);
std::optional<int> barcodeOf(const VDImage &img);

static double now() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

static std::optional<double> luma(const VDImage &img, int x, int y) {
    auto s = PixelProbe::sample(img, x, y);
    if (!s) return std::nullopt;
    if (s->ycbcr) return double(s->y) / double((1 << s->bits) - 1);
    return double(s->r + s->g + s->b) / (3 * 255);
}

/// The burned-in frame number of the test pattern videos (16 blocks of 32 x 32 px, top-left).
std::optional<int> barcodeOf(const VDImage &img) {
    if (img.width < 512 || img.height < 32) return std::nullopt;
    int v = 0;
    for (int k = 0; k < 16; k++) {
        auto l = luma(img, k * 32 + 16, 16);
        if (!l) return std::nullopt;
        if (*l > 0.5) v |= 1 << k;
    }
    return v;
}

struct Latency {
    std::vector<double> samples;
    void add(double s) { samples.push_back(s); }
    std::string summary() const {
        if (samples.empty()) return "n/a";
        auto s = samples;
        std::sort(s.begin(), s.end());
        auto p = [&](double q) { return s[std::min(s.size() - 1, size_t(double(s.size() - 1) * q))] * 1000; };
        double avg = 0;
        for (double x : s) avg += x;
        avg = avg / double(s.size()) * 1000;
        int instant = int(std::count_if(s.begin(), s.end(), [](double x) { return x < 0.002; }));
        return format("avg %.2fms  p50 %.2fms  p95 %.2fms  max %.2fms  (%d/%zu instant <2ms)", avg, p(0.5), p(0.95),
                      p(1.0), instant, s.size());
    }
};

/// Integer argument; `fallback` when it is not a number.
static long long toInt(const std::string &s, long long fallback) {
    char *end = nullptr;
    long long v = std::strtoll(s.c_str(), &end, 10);
    return end == s.c_str() ? fallback : v;
}

/// The command line as UTF-8 (on Windows argv is in the ANSI code page, so read the wide one).
static Args arguments(int argc, char **argv) {
    Args args;
#if defined(_WIN32)
    (void)argc;
    (void)argv;
    int wargc = 0;
    if (LPWSTR *wargv = CommandLineToArgvW(GetCommandLineW(), &wargc)) {
        for (int i = 1; i < wargc; i++) args.push_back(pathString(fs::path(std::wstring(wargv[i]))));
        LocalFree(wargv);
    }
    SetConsoleOutputCP(CP_UTF8);
#else
    for (int i = 1; i < argc; i++) args.emplace_back(argv[i]);
#endif
    return args;
}

static void usage() {
    printf("usage: tplayer-verify [--hw | --no-hw] [--budget-mb N] [--naive STEPS] [--quick] file...\n"
           "       tplayer-verify --encode --out DIR [--presets a,b] [--robustness] VIDEO...\n"
           "       tplayer-verify --audio [--seconds N] FILE...\n"
           "       tplayer-verify --audio-deep FILE\n"
           "       tplayer-verify --changes VIDEO [FROM] [COUNT] [dump]\n"
           "       tplayer-verify --subs VIDEO [SUBFILE...] [--png DIR] [--size WxH] [--bench]\n");
}

int main(int argc, char **argv) {
    Args args = arguments(argc, argv);
    if (!args.empty()) {
        const std::string mode = args[0];
        Args rest(args.begin() + 1, args.end());
        if (mode == "--encode") return encodeCheck(rest);
        if (mode == "--audio") return audioCheck(rest);
        if (mode == "--audio-deep") return audioDeepCheck(rest);
        if (mode == "--changes") return changeCheck(rest);
        if (mode == "--subs") return subtitleCheck(rest);
    }
    int64_t budgetMB = 2048;
    bool quick = false, allowHW = false;
    int naiveSteps = 0;
    Args paths;
    for (size_t a = 0; a < args.size(); a++) {
        const std::string &arg = args[a];
        bool hasValue = a + 1 < args.size();
        if (arg == "--budget-mb" && hasValue) budgetMB = toInt(args[++a], budgetMB);
        else if (arg == "--naive" && hasValue) naiveSteps = int(toInt(args[++a], 60));
        else if (arg == "--quick") quick = true;
        else if (arg == "--hw") allowHW = true;
        else if (arg == "--no-hw") allowHW = false;
        else paths.push_back(arg);
    }
    if (paths.empty()) {
        usage();
        return 2;
    }
    int failures = 0;
    for (const std::string &path : paths) {
        printf("\n=== %s\n", fileName(path).c_str());
        double t0 = now();
        std::shared_ptr<VideoSource> src;
        try {
            src = std::make_shared<VideoSource>(path, std::function<bool(double)>(), allowHW);
        } catch (const std::exception &e) {
            printf("  OPEN FAILED: %s\n", e.what());
            failures++;
            continue;
        }
        double tOpen = now() - t0;
        const MediaIndex &idx = *src->index;
        int n = idx.count();
        const StreamInfo &i = src->info;
        printf("  %dx%d %s %s [%s]  decoder: %s\n", i.width, i.height, i.codecName.c_str(), i.pixelFormat.c_str(),
               i.formatName.c_str(), i.decoderDescription.c_str());
        printf("  frames %d (header says %lld)  keyframes %zu  GOP avg %.1f max %d  open+index %.0fms\n", n,
               (long long)i.headerFrameCount, idx.keyframes.size(), idx.gopStats().average, idx.gopStats().maximum,
               tOpen * 1000);

        // ---- 1. Ground truth: sequential decode
        char err[256];
        VDDecoder *ref = vd_open_ex(path.c_str(), allowHW ? 1 : 0, err, sizeof err);
        if (!ref) {
            printf("  ref open failed\n");
            failures++;
            continue;
        }
        const SeekPoint sp0 = idx.seekPoints[0];
        vd_seek_keyframe(ref, sp0.pts, sp0.dts);
        FrameMapper refMapper(idx);
        std::vector<std::optional<uint64_t>> truth(static_cast<size_t>(n));
        std::optional<int> codeOffset;
        int codeMismatches = 0, unmatched = 0, produced = 0;
        double tSeq = now();
        std::string pixfmt;
        for (;;) {
            VDFrameInfo info;
            VDImage *img = nullptr;
            int r = vd_decode_next(ref, &info, &img);
            if (r <= 0) {
                if (r < 0) printf("  sequential decode error %d\n", r);
                break;
            }
            if (!img) continue;
            std::unique_ptr<VDImage, void (*)(VDImage *)> guard(img, vd_image_free);
            if (info.pts < sp0.pts) continue;
            auto k = refMapper.map(info.pts, info.pos);
            if (!k) {
                unmatched++;
                continue;
            }
            if (pixfmt.empty())
                pixfmt = PixelProbe::formatName(*img) + " " + std::to_string(img->width) + "x" + std::to_string(img->height);
            truth[size_t(*k)] = PixelProbe::hash(*img);
            produced++;
            if (auto c = barcodeOf(*img)) {
                if (!codeOffset) codeOffset = *c - *k;
                if (*c - *k != *codeOffset) {
                    codeMismatches++;
                    if (codeMismatches <= 5) printf("    barcode mismatch: frame %d shows %d\n", *k, *c);
                }
            }
        }
        vd_close(ref);
        double seqTime = now() - tSeq;
        int notProduced = int(std::count_if(truth.begin(), truth.end(), [](auto &t) { return !t; }));
        std::string offset = codeOffset ? std::to_string(*codeOffset) : "-";
        printf("  sequential: %d frames in %.2fs (%.0f fps)  output %s  not-produced %d  unmatched-pts %d  barcode "
               "offset %s mismatches %d\n",
               produced, seqTime, produced / seqTime, pixfmt.c_str(), notProduced, unmatched, offset.c_str(),
               codeMismatches);
        uint64_t digest = 0xcbf29ce484222325ULL;
        for (auto &t : truth) digest = (digest ^ (t ? *t : 0)) * 0x100000001b3ULL;
        printf("  digest %016llx\n", (unsigned long long)digest);
        if (codeMismatches > 0 || unmatched > 0) failures++;

        // ---- 2. Engine
        DecodeEngine engine(src, budgetMB << 20);
        engine.start();
        int wrong = 0, missingCount = 0;
        auto check = [&](int k, const FramePtr &f) {
            const auto &t = truth[size_t(k)];
            if (!f) {
                if (t) {
                    missingCount++;
                    if (missingCount <= 5) printf("    engine missing frame %d\n", k);
                }
                return;
            }
            if (t && *t != PixelProbe::hash(*f->image)) {
                wrong++;
                if (wrong <= 5) {
                    auto code = barcodeOf(*f->image);
                    printf("    WRONG PIXELS at frame %d%s\n", k, code ? format(" (barcode %d)", *code).c_str() : "");
                }
            }
        };
        auto step = [&](int k, int dir, Latency &lat) {
            double t = now();
            engine.setFocus(k, dir);
            FramePtr f = engine.waitForFrame(k, 10);
            lat.add(now() - t);
            check(k, f);
        };

        // A: hold "previous frame" from the end, as fast as frames arrive.
        int backCount = quick ? std::min(n, 400) : n;
        Latency latBack;
        double tA = now();
        for (int k = n - 1; k >= n - backCount; k--) step(k, -1, latBack);
        double tAll = now() - tA;
        printf("  [A] step back %d frames, no pause: total %.2fs (%.0f steps/s)\n", backCount, tAll, backCount / tAll);
        printf("      latency %s\n", latBack.summary().c_str());

        // B: step back at ~30 Hz key-repeat rate from a fresh cache in the middle of the file.
        engine.clearCache();
        Latency latBack30;
        int startB = std::min(n - 1, n / 2 + idx.gopStats().maximum / 2);
        for (int k = startB; k >= std::max(0, startB - (quick ? 150 : 300)); k--) {
            step(k, -1, latBack30);
            std::this_thread::sleep_for(std::chrono::microseconds(33333));
        }
        printf("  [B] step back @30Hz from mid-file (cold cache): %s\n", latBack30.summary().c_str());

        // C: random jumps (cold) + step forward
        engine.clearCache();
        std::mt19937 rng(12345);
        std::uniform_int_distribution<int> dist(0, n - 1);
        Latency latJump;
        for (int j = 0; j < (quick ? 40 : 120); j++) step(dist(rng), 1, latJump);
        printf("  [C] random jump: %s\n", latJump.summary().c_str());
        Latency latFwd;
        for (int k = 0; k < std::min(n, quick ? 200 : 600); k++) step(k, 1, latFwd);
        printf("  [D] step forward from 0: %s\n", latFwd.summary().c_str());

        EngineSnapshot snap = engine.snapshot();
        printf("  engine: decoded %d frames, %d seeks, cache %d frames / %.0f MB, missing %d, unmatched %d\n",
               snap.decodedFrames, snap.seeks, snap.cachedFrames, double(snap.cachedBytes) / 1048576,
               snap.missingFrames, snap.unmatchedFrames);
        bool ok = wrong == 0 && missingCount == 0;
        printf("  RESULT: wrong pixels %d, missing %d -> %s\n", wrong, missingCount, ok ? "OK" : "FAIL");
        if (!ok) failures++;
        engine.stop();

        // ---- 3. Naive approach for comparison: seek to the keyframe and decode up to the target for
        // every step back from the end.
        if (naiveSteps > 0) {
            VDDecoder *nd = vd_open_ex(path.c_str(), allowHW ? 1 : 0, err, sizeof err);
            if (!nd) continue;
            Latency latNaive;
            for (int k = n - 1; k > std::max(0, n - 1 - naiveSteps); k--) {
                double t = now();
                const SeekPoint &sp = idx.seekPoint(k);
                vd_seek_keyframe(nd, sp.pts, sp.dts);
                FrameMapper nm(idx);
                nm.reset(sp.firstFrame);
                for (;;) {
                    VDFrameInfo info;
                    VDImage *img = nullptr;
                    if (vd_decode_next(nd, &info, &img) <= 0) break;
                    vd_image_free(img);
                    auto j = nm.map(info.pts, info.pos);
                    if (j && *j >= k) break;
                }
                latNaive.add(now() - t);
            }
            vd_close(nd);
            printf("  [naive] seek+decode per back step: %s\n", latNaive.summary().c_str());
        }
    }
    if (failures == 0) printf("\nALL OK\n");
    else printf("\nFAILURES: %d\n", failures);
    return failures == 0 ? 0 : 1;
}
