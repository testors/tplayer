// tplayer-verify --subs VIDEO [SUBTITLE_FILE...] [--png DIR] [--size WxH] [--bench]
// Lists the subtitle streams (embedded, given files, or files found next to the video), decodes each,
// prints the frames every cue is shown on and optionally renders PNGs of cue starts.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "core/FrameExport.h"
#include "core/Subtitles.h"
#include "core/Util.h"
#include "core/VideoSource.h"

using namespace tp;

/// A subtitle render (premultiplied BGRA) drawn over a plain canvas, as a PNG file.
static bool saveComposite(const std::string &file, int w, int h, const SubtitleTrack::Rendered &r) {
    std::vector<uint8_t> canvas(size_t(w) * size_t(h) * 4);
    const uint8_t bg[4] = {uint8_t(std::lround(0.45 * 255)), uint8_t(std::lround(0.35 * 255)),
                           uint8_t(std::lround(0.25 * 255)), 255}; // B, G, R, A
    for (size_t i = 0; i < canvas.size(); i += 4) std::copy(bg, bg + 4, canvas.begin() + std::ptrdiff_t(i));
    // Source over, both premultiplied; clipped to the canvas.
    const uint8_t *src = r.pixels.get();
    for (int y = std::max(0, -r.y); src && y < r.h && r.y + y < h; y++) {
        for (int x = std::max(0, -r.x); x < r.w && r.x + x < w; x++) {
            const uint8_t *s = src + (size_t(y) * size_t(r.w) + size_t(x)) * 4;
            uint8_t *d = canvas.data() + (size_t(r.y + y) * size_t(w) + size_t(r.x + x)) * 4;
            int inv = 255 - s[3];
            for (int c = 0; c < 4; c++) d[c] = uint8_t(std::min(255, s[c] + (d[c] * inv + 127) / 255));
        }
    }
    std::string error;
    if (!writeFile(file, encodePNGFromBGRA(canvas.data(), w, h, w * 4), &error)) {
        printf("    !! %s\n", error.c_str());
        return false;
    }
    return true;
}

int subtitleCheck(std::vector<std::string> args) {
    std::string pngDir, video;
    bool bench = false;
    int w = 1280, h = 720;
    std::vector<std::string> files;
    for (size_t i = 0; i < args.size(); i++) {
        const std::string &a = args[i];
        bool hasValue = i + 1 < args.size();
        if (a == "--png" && hasValue) pngDir = args[++i];
        else if (a == "--bench") bench = true;
        else if (a == "--size" && hasValue) {
            auto p = split(args[++i], 'x');
            if (p.size() == 2) {
                w = std::atoi(p[0].c_str());
                h = std::atoi(p[1].c_str());
            }
        } else if (video.empty()) video = a;
        else files.push_back(a);
    }
    if (video.empty() || w <= 0 || h <= 0) {
        printf("usage: tplayer-verify --subs VIDEO [SUBFILE...] [--png DIR] [--size WxH] [--bench]\n");
        return 2;
    }
    std::unique_ptr<VideoSource> src;
    try {
        src = std::make_unique<VideoSource>(video);
    } catch (const std::exception &e) {
        printf("error: %s\n", e.what());
        return 1;
    }
    const MediaIndex &idx = *src->index;
    std::string containerStart = src->info.containerStartTime ? format("%g", *src->info.containerStartTime) : "-";
    printf("video: %s  %dx%d  %d frames  first pts %.6f s  container start %s\n", fileName(video).c_str(),
           src->info.width, src->info.height, idx.count(), idx.ptsSeconds(0), containerStart.c_str());
    std::vector<std::shared_ptr<SubtitleSource>> sources;
    if (src->subtitles) sources.push_back(src->subtitles);
    std::vector<std::string> externals = files.empty() ? SubtitleSource::matchingFiles(video) : files;
    for (const std::string &f : externals) {
        try {
            sources.push_back(SubtitleSource::load(f));
        } catch (const std::exception &e) {
            printf("  %s: %s\n", fileName(f).c_str(), e.what());
        }
    }
    if (!pngDir.empty()) {
        std::error_code ec;
        fs::create_directories(u8path(pngDir), ec);
    }
    int failures = 0;
    using clk = std::chrono::steady_clock;
    for (auto &s : sources) {
        double origin = s->timeOrigin(*src);
        std::string sourceName = s->file.empty() ? std::string("embedded") : fileName(s->file);
        for (const SubtitleStream &st : s->streams) {
            std::string name = format("%s #%d %s [%s] %s", sourceName.c_str(), st.streamIndex, st.codec.c_str(),
                                      st.language.c_str(), st.title.c_str()) +
                               (st.isDefault ? " default" : "") + (st.isBitmap ? " bitmap" : "");
            auto t0 = clk::now();
            std::unique_ptr<SubtitleTrack> track;
            try {
                track = std::make_unique<SubtitleTrack>(s, st, src->info.width, src->info.height);
            } catch (const std::exception &e) {
                printf("%s: %s\n", name.c_str(), e.what());
                failures++;
                continue;
            }
            printf("%s: %d events, %lld packets, decoded in %.1f ms, origin %g\n", name.c_str(), track->eventCount,
                   (long long)st.packetCount, std::chrono::duration<double, std::milli>(clk::now() - t0).count(),
                   origin);
            if (bench) {
                track->invalidate();
                std::vector<double> times;
                int images = 0;
                for (int i = 0; i < idx.count(); i++) {
                    auto a = clk::now();
                    if (track->render(idx.subtitleMs(i, origin, 0), w, h, 1).kind == SubtitleTrack::Rendered::Image)
                        images++;
                    times.push_back(std::chrono::duration<double, std::milli>(clk::now() - a).count());
                }
                auto sorted = times;
                std::sort(sorted.begin(), sorted.end());
                double avg = 0;
                for (double t : times) avg += t;
                printf("  render %dx%d: avg %.3f ms, p99 %.3f ms, max %.3f ms over %zu frames (%d new images)\n", w, h,
                       avg / double(times.size()), sorted[sorted.size() * 99 / 100], sorted.back(), times.size(),
                       images);
            }
            // Walk the cues with "next subtitle" and report the frames each one is shown on.
            int64_t t = INT64_MIN / 2;
            for (int n = 0; n < 50; n++) {
                auto s0 = track->step(t, 1);
                if (!s0) break;
                t = *s0;
                int f0 = idx.firstFrameAtSubtitleMs(*s0, origin, 0);
                auto cue = f0 < idx.count() ? track->cue(idx.subtitleMs(f0, origin, 0)) : std::nullopt;
                if (!cue) {
                    printf("  %8.3f s  (no frame shows it)\n", double(*s0) / 1000.0);
                    continue;
                }
                int f1 = idx.firstFrameAtSubtitleMs(cue->endMs, origin, 0) - 1;
                printf("  %8.3f -> %8.3f s  frames %5d-%-5d  %s\n", double(cue->startMs) / 1000.0,
                       double(cue->endMs) / 1000.0, f0, f1, cue->text.empty() ? "(bitmap)" : cue->text.c_str());
                // The frame before the start must not show this cue.
                if (f0 > 0) {
                    auto prev = track->cue(idx.subtitleMs(f0 - 1, origin, 0));
                    if (prev && prev->startMs == cue->startMs) {
                        printf("    !! frame %d already shows it\n", f0 - 1);
                        failures++;
                    }
                }
                if (!pngDir.empty()) {
                    track->invalidate();
                    auto r = track->render(idx.subtitleMs(f0, origin, 0), w, h, 1);
                    if (r.kind != SubtitleTrack::Rendered::Image) {
                        printf("    !! nothing rendered\n");
                        failures++;
                        continue;
                    }
                    std::string file = pathString(u8path(pngDir) /
                                                  u8path(format("%s_%d_%d.png", sourceName.c_str(), st.streamIndex, f0)));
                    if (!saveComposite(file, w, h, r)) failures++;
                }
            }
        }
    }
    if (failures == 0) printf("subtitles OK\n");
    else printf("%d problem(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
