// tplayer-verify --audio [--seconds N] FILE... | --audio-deep FILE | --changes VIDEO [FROM] [COUNT] [DUMP]

#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "core/AudioDecoder.h"
#include "core/BatchEncoder.h"
#include "core/Frame.h"
#include "core/Subprocess.h"
#include "core/Util.h"
#include "core/VideoSource.h"

using namespace tp;

static double nowMs() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/// Number argument; `fallback` when it is not a number.
static double toNumber(const std::string &s, double fallback) {
    char *end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    return end == s.c_str() ? fallback : v;
}

/// ffmpeg's own decode of a stream as interleaved stereo float. ffmpeg's messages go to the console.
static std::vector<float> reference(const std::string &ffmpeg, const std::vector<std::string> &args) {
    std::mutex m;
    std::string data;
    Process p;
    p.onStdout = [&](const char *chunk, size_t size) {
        std::lock_guard<std::mutex> g(m);
        data.append(chunk, size);
    };
    p.onStderr = [](const char *chunk, size_t size) { fwrite(chunk, 1, size, stderr); };
    std::string error;
    fflush(stdout);
    if (!p.start(ffmpeg, args, &error)) {
        printf("  cannot run ffmpeg: %s\n", error.c_str());
        return {};
    }
    int status = p.wait();
    fflush(stderr);
    if (status != 0) printf("  ffmpeg failed (exit status %d)\n", status);
    std::lock_guard<std::mutex> g(m);
    std::vector<float> out(data.size() / sizeof(float));
    std::memcpy(out.data(), data.data(), out.size() * sizeof(float));
    return out;
}

/// Shift (in samples) at which our samples match the reference, and the remaining difference.
static std::pair<int, float> bestMatch(const float *l, const float *r, int frames, const std::vector<float> &ref,
                                       int want, int window, int minOverlap) {
    int refFrames = int(ref.size() / 2);
    std::pair<int, float> best{INT32_MAX, INFINITY};
    for (int shift = -window; shift <= window; shift++) {
        float d = 0;
        int n = 0;
        for (int k = 0; k < frames; k++) {
            int i = want + shift + k;
            if (i < 0 || i >= refFrames) continue;
            d = std::max({d, std::fabs(l[k] - ref[size_t(2 * i)]), std::fabs(r[k] - ref[size_t(2 * i + 1)])});
            n++;
            if (d >= best.second) break;
        }
        if (n >= minOverlap && d < best.second) best = {shift, d};
    }
    return best;
}

/// Time to seek anywhere in a file and get the first samples (playback start latency).
static void audioSeekTiming(const std::string &path, int streamIndex) {
    std::unique_ptr<AudioDecoder> dec;
    try {
        dec = std::make_unique<AudioDecoder>(path, streamIndex);
    } catch (const std::exception &) {
        return;
    }
    std::vector<float> l(4096), r(4096);
    std::vector<std::string> times;
    for (double t : {0.2, 600.0, 1200.0, 30.0, 1400.0, 0.0, 900.0, 5.0}) {
        double t0 = nowMs();
        dec->seek(t);
        double pts;
        dec->read(l.data(), r.data(), 4096, &pts);
        times.push_back(format("%.1f", nowMs() - t0));
    }
    printf("  seek+first read: %s ms\n", join(times, ", ").c_str());
}

/// The stream to play and its decoder; prints a line and returns nullptr when there is none.
static std::unique_ptr<AudioDecoder> openAudio(const std::string &path, std::vector<AudioStreamInfo> &streams,
                                               std::optional<int> &best) {
    std::tie(streams, best) = AudioDecoder::streams(path);
    if (!best) {
        printf("%s: no audio\n", fileName(path).c_str());
        return nullptr;
    }
    try {
        return std::make_unique<AudioDecoder>(path, streams[size_t(*best)].streamIndex);
    } catch (const std::exception &e) {
        printf("%s: %s\n", fileName(path).c_str(), e.what());
        return nullptr;
    }
}

int audioCheck(std::vector<std::string> args) {
    double seconds = 60;
    std::vector<std::string> files;
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == "--seconds" && i + 1 < args.size()) seconds = toNumber(args[++i], seconds);
        else files.push_back(args[i]);
    }
    std::string ffmpeg = BatchEncoder::ffmpegPath();
    if (files.empty() || ffmpeg.empty()) {
        printf("usage: tplayer-verify --audio [--seconds N] FILE... (needs ffmpeg)\n");
        return 2;
    }
    int failures = 0;
    std::vector<float> l(4096), r(4096);
    for (const std::string &path : files) {
        std::vector<AudioStreamInfo> streams;
        std::optional<int> best;
        auto decoder = openAudio(path, streams, best);
        if (!decoder) {
            if (best) failures++;
            continue;
        }
        AudioDecoder &dec = *decoder;
        const AudioStreamInfo &stream = streams[size_t(*best)];
        int rate = dec.sampleRate();
        printf("== %s: %zu audio stream(s), playing #%d %s\n", fileName(path).c_str(), streams.size(),
               stream.streamIndex, dec.info.summary().c_str());
        auto ref = reference(ffmpeg, {"-hide_banner", "-loglevel", "error", "-nostdin", "-i", path, "-map",
                                      format("0:%d", stream.streamIndex), "-t", format("%g", seconds), "-ac", "2",
                                      "-f", "f32le", "-c:a", "pcm_f32le", "-"});
        int refFrames = int(ref.size() / 2);
        printf("  reference: %d frames (%.1f s)%s\n", refFrames, double(refFrames) / rate,
               refFrames == 0 ? "  <-- FAIL" : "");
        if (refFrames == 0) {
            // Nothing to compare with: not a pass.
            failures++;
            audioSeekTiming(path, stream.streamIndex);
            continue;
        }
        // 1. Continuous decode from the start.
        int pos = 0;
        float maxDiff = 0;
        double firstPts = NAN;
        while (pos < refFrames) {
            double pts;
            int n = dec.read(l.data(), r.data(), 4096, &pts);
            if (n <= 0) break;
            if (std::isnan(firstPts)) firstPts = pts;
            for (int k = 0; k < n && pos + k < refFrames; k++) {
                size_t i = size_t(2 * (pos + k));
                maxDiff = std::max({maxDiff, std::fabs(l[size_t(k)] - ref[i]), std::fabs(r[size_t(k)] - ref[i + 1])});
            }
            pos += n;
        }
        bool okSeq = maxDiff < 1e-6f && pos >= refFrames;
        printf("  sequential: %d frames, first pts %.4f s, max diff %.2g%s\n", pos, firstPts, double(maxDiff),
               okSeq ? "" : "  <-- FAIL");
        if (!okSeq) failures++;
        // 2. Seeks: the first sample returned must be the reference sample at that time.
        double origin = std::isnan(firstPts) ? 0 : firstPts;
        double refSeconds = double(refFrames) / rate;
        for (double t : {0.0, 1.0, 7.3333, 13.5, 29.97, refSeconds * 0.8, 2.25}) {
            if (t >= refSeconds - 1) continue;
            double t0 = nowMs();
            dec.seek(origin + t);
            double pts;
            int n = dec.read(l.data(), r.data(), 4096, &pts);
            double ms = nowMs() - t0;
            if (n <= 0) {
                printf("  seek %.3f: no data  <-- FAIL\n", t);
                failures++;
                continue;
            }
            int want = int(std::lround(t * rate));
            auto [shift, diff] = bestMatch(l.data(), r.data(), n, ref, want, 48, 1);
            bool ok = diff < 1e-6f && std::abs(shift) <= rate / 1000;
            printf("  seek %7.3f s -> reported %.6f s, matches the reference at %+d samples (%.2f ms), max diff %.2g, "
                   "took %.1f ms%s\n",
                   t, pts - origin, shift, shift * 1000.0 / rate, double(diff), ms, ok ? "" : "  <-- FAIL");
            if (!ok) failures++;
        }
        audioSeekTiming(path, stream.streamIndex);
    }
    if (failures == 0) printf("audio OK\n");
    else printf("%d problem(s)\n", failures);
    return failures == 0 ? 0 : 1;
}

int audioDeepCheck(std::vector<std::string> args) {
    std::string ffmpeg = BatchEncoder::ffmpegPath();
    if (args.empty() || ffmpeg.empty()) {
        printf("usage: tplayer-verify --audio-deep FILE (needs ffmpeg)\n");
        return 2;
    }
    std::string path = args[0];
    std::vector<AudioStreamInfo> streams;
    std::optional<int> best;
    auto decoder = openAudio(path, streams, best);
    if (!decoder) return 1;
    AudioDecoder &dec = *decoder;
    int streamIndex = streams[size_t(*best)].streamIndex;
    int rate = dec.sampleRate();
    int failures = 0;
    std::vector<float> l(4096), r(4096);
    for (double t : {100.0, 333.333, 600.5, 905.125, 1200.25, 1400.0, 50.0, 1000.0}) {
        auto ref = reference(ffmpeg, {"-hide_banner", "-loglevel", "error", "-nostdin", "-ss", format("%.6f", t), "-i",
                                      path, "-map", format("0:%d", streamIndex), "-t", "1", "-ac", "2", "-f", "f32le",
                                      "-c:a", "pcm_f32le", "-"});
        double t0 = nowMs();
        dec.seek(t);
        double pts;
        int n = dec.read(l.data(), r.data(), 4096, &pts);
        double ms = nowMs() - t0;
        if (n <= 0) {
            printf("seek %.3f: no data\n", t);
            failures++;
            continue;
        }
        auto [shift, diff] = bestMatch(l.data(), r.data(), std::min(n, 2048), ref, 0, rate / 2, 1000);
        float peak = 0;
        for (int k = 0; k < n; k++) peak = std::max(peak, std::fabs(l[size_t(k)]));
        bool ok = diff < 1e-6f && std::abs(shift) <= rate / 1000;
        std::string where = shift == INT32_MAX ? std::string("nowhere") : format("%+d samples", shift);
        printf("seek %8.3f s -> pts %.6f, peak %.3f, matches ffmpeg at %s (diff %.2g), %.0f ms%s\n", t, pts,
               double(peak), where.c_str(), double(diff), ms, ok ? "" : "  <-- FAIL");
        if (!ok) failures++;
    }
    return failures == 0 ? 0 : 1;
}

int changeCheck(std::vector<std::string> args) {
    if (args.empty()) {
        printf("usage: tplayer-verify --changes VIDEO [FROM] [COUNT]\n");
        return 2;
    }
    std::string path = args[0];
    int from = args.size() > 1 ? std::atoi(args[1].c_str()) : 0;
    int count = args.size() > 2 ? std::atoi(args[2].c_str()) : 300;
    std::unique_ptr<VideoSource> source;
    try {
        source = std::make_unique<VideoSource>(path);
    } catch (const std::exception &e) {
        printf("%s: %s\n", fileName(path).c_str(), e.what());
        return 1;
    }
    const MediaIndex &idx = *source->index;
    from = std::clamp(from, 0, idx.count() - 1);
    char err[256];
    VDDecoder *d = vd_open(path.c_str(), err, sizeof err);
    if (!d) return 1;
    const SeekPoint sp = idx.seekPoint(from);
    vd_seek_keyframe(d, sp.pts, sp.dts);
    FrameMapper mapper(idx);
    mapper.reset(sp.firstFrame);
    std::map<int, FrameSignature> sigs;
    std::vector<double> times;
    while (int(sigs.size()) < count + 1) {
        VDFrameInfo info;
        VDImage *img = nullptr;
        if (vd_decode_next(d, &info, &img) <= 0) break;
        if (!img) continue;
        auto k = mapper.map(info.pts, info.pos);
        if (k && *k >= from && *k <= from + count) {
            double t0 = nowMs();
            if (auto s = FrameSignature::make(*img)) sigs[*k] = *s;
            times.push_back(nowMs() - t0);
        }
        vd_image_free(img);
    }
    vd_close(d);
    int bins[6] = {0};
    const float edges[] = {0.5f, 1, 1.5f, 3, 10};
    std::string line;
    std::vector<float> diffs;
    for (int k = from + 1; k <= from + count; k++) {
        if (!sigs.count(k - 1) || !sigs.count(k)) continue;
        float dd = sigs[k].difference(sigs[k - 1]);
        diffs.push_back(dd);
        int b = 5;
        for (int e = 0; e < 5; e++)
            if (dd < edges[e]) {
                b = e;
                break;
            }
        bins[b]++;
        line += dd <= FrameSignature::threshold ? '=' : '|';
        if (line.size() == 100) {
            printf("%s\n", line.c_str());
            line.clear();
        }
    }
    if (!line.empty()) printf("%s\n", line.c_str());
    if (args.size() > 3) {
        // Raw differences of the first 60 frames (any 4th argument).
        std::vector<std::string> raw;
        for (size_t i = 0; i < std::min<size_t>(diffs.size(), 60); i++) raw.push_back(format("%.1f", double(diffs[i])));
        printf("%s\n", join(raw, " ").c_str());
    }
    printf("legend: '=' same picture as the previous frame, '|' changed\n");
    printf("max block difference histogram: <0.5: %d  0.5-1: %d  1-1.5: %d  1.5-3: %d  3-10: %d  >=10: %d\n", bins[0],
           bins[1], bins[2], bins[3], bins[4], bins[5]);
    float sameMax = 0, changedMin = INFINITY;
    for (float x : diffs) {
        if (x <= FrameSignature::threshold) sameMax = std::max(sameMax, x);
        else changedMin = std::min(changedMin, x);
    }
    double avg = 0;
    for (double t : times) avg += t;
    printf("largest 'same' difference %.2f, smallest 'changed' difference %.2f; signature %.2f ms avg\n",
           double(sameMax), std::isinf(changedMin) ? 0.0 : double(changedMin),
           avg / double(std::max<size_t>(times.size(), 1)));
    return 0;
}
