#include "AudioPlayer.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "AudioLatency.h"
#include "miniaudio.h"

extern "C" {
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/channel_layout.h>
#include <libavutil/frame.h>
#include <libavutil/opt.h>
}

namespace tp {

double AudioPlayer::hostNow() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

namespace {

/// Pitch-preserving tempo change with FFmpeg's atempo filter (chained for rates below 0.5 / above 2).
class Tempo {
public:
    Tempo(int sampleRate, double rate) : sr_(sampleRate) {
        graph_ = avfilter_graph_alloc();
        if (!graph_) return;
        char args[256];
        snprintf(args, sizeof args, "time_base=1/%d:sample_rate=%d:sample_fmt=fltp:channel_layout=stereo", sr_, sr_);
        if (avfilter_graph_create_filter(&src_, avfilter_get_by_name("abuffer"), "in", args, nullptr, graph_) < 0) return;
        if (avfilter_graph_create_filter(&sink_, avfilter_get_by_name("abuffersink"), "out", nullptr, nullptr, graph_) < 0)
            return;
        AVFilterContext *prev = src_;
        double r = rate;
        std::vector<double> stages;
        while (r < 0.5 - 1e-9) {
            stages.push_back(0.5);
            r /= 0.5;
        }
        while (r > 2 + 1e-9) {
            stages.push_back(2);
            r /= 2;
        }
        stages.push_back(r);
        int n = 0;
        for (double s : stages) {
            AVFilterContext *t = nullptr;
            char a[64], name[32];
            snprintf(a, sizeof a, "tempo=%.6f", s);
            snprintf(name, sizeof name, "atempo%d", n++);
            if (avfilter_graph_create_filter(&t, avfilter_get_by_name("atempo"), name, a, nullptr, graph_) < 0) return;
            if (avfilter_link(prev, 0, t, 0) < 0) return;
            prev = t;
        }
        // Keep planar float stereo at the end (atempo would happily negotiate a packed format).
        AVFilterContext *fmt = nullptr;
        if (avfilter_graph_create_filter(&fmt, avfilter_get_by_name("aformat"), "fmt",
                                         "sample_fmts=fltp:channel_layouts=stereo", nullptr, graph_) < 0)
            return;
        if (avfilter_link(prev, 0, fmt, 0) < 0 || avfilter_link(fmt, 0, sink_, 0) < 0) return;
        if (avfilter_graph_config(graph_, nullptr) < 0) return;
        ok_ = true;
    }
    ~Tempo() { avfilter_graph_free(&graph_); }
    bool ok() const { return ok_; }

    /// Feeds planar stereo samples (nullptr / 0: end of stream) and appends the output.
    void process(const float *l, const float *r, int n, std::vector<float> &outL, std::vector<float> &outR) {
        if (!ok_) return;
        if (n > 0) {
            AVFrame *f = av_frame_alloc();
            f->format = AV_SAMPLE_FMT_FLTP;
            f->sample_rate = sr_;
            av_channel_layout_default(&f->ch_layout, 2);
            f->nb_samples = n;
            f->pts = pts_;
            pts_ += n;
            if (av_frame_get_buffer(f, 0) < 0) {
                av_frame_free(&f);
                return;
            }
            std::copy(l, l + n, reinterpret_cast<float *>(f->extended_data[0]));
            std::copy(r, r + n, reinterpret_cast<float *>(f->extended_data[1]));
            if (av_buffersrc_add_frame(src_, f) < 0) { /* dropped: the output just has a gap */ }
            av_frame_free(&f);
        } else {
            if (av_buffersrc_add_frame(src_, nullptr) < 0) { /* already flushed */ }
        }
        AVFrame *o = av_frame_alloc();
        while (av_buffersink_get_frame(sink_, o) >= 0) {
            if (o->format != AV_SAMPLE_FMT_FLTP || !o->extended_data[0] || !o->extended_data[1]) {
                av_frame_unref(o);
                continue;
            }
            const float *ol = reinterpret_cast<const float *>(o->extended_data[0]);
            const float *orr = reinterpret_cast<const float *>(o->extended_data[1]);
            outL.insert(outL.end(), ol, ol + o->nb_samples);
            outR.insert(outR.end(), orr, orr + o->nb_samples);
            av_frame_unref(o);
        }
        av_frame_free(&o);
    }

private:
    int sr_;
    AVFilterGraph *graph_ = nullptr;
    AVFilterContext *src_ = nullptr, *sink_ = nullptr;
    int64_t pts_ = 0;
    bool ok_ = false;
};

struct Segment {
    uint64_t start;  // absolute frame number in the ring
    double media0;   // media time of that frame
    double step;     // media seconds per output frame
};

} // namespace

struct AudioPlayer::Impl {
    std::shared_ptr<AudioDecoder> decoder;
    int sr = 48000;

    // Output
    ma_device device{};
    bool deviceOpen = false;
    bool deviceRunning = false;
    std::atomic<double> latency{0.05};
    std::atomic<float> volume{1};
    std::atomic<double> lastError{0};
    std::atomic<bool> realign{false}; // the output moved to another device

    // Shared with the audio callback and the producer (guarded by m).
    std::mutex m;
    std::condition_variable cv;
    static constexpr uint64_t capacity = 1 << 19; // ~10 s at 48 kHz
    std::vector<float> ringL = std::vector<float>(capacity), ringR = std::vector<float>(capacity);
    uint64_t writeIdx = 0;
    double readPos = 0;
    std::deque<Segment> segments;
    bool active = false;
    bool aligned = false;
    int generation = 0;
    double anchorHost = 0, anchorMedia = 0, clockRate = 1, delay = 0;
    double rate = 1;
    bool eof = false;
    bool quit = false;

    std::thread producer;

    double clockAt(double host) const { return anchorMedia + (host - anchorHost) * clockRate - delay; }

    double mediaAt(double pos) const {
        // Segment containing pos (segments are in order; the last one starting at or before pos).
        for (auto it = segments.rbegin(); it != segments.rend(); ++it)
            if (double(it->start) <= pos) return it->media0 + (pos - double(it->start)) * it->step;
        return segments.empty() ? 0 : segments.front().media0;
    }

    double stepAt(double pos) const {
        for (auto it = segments.rbegin(); it != segments.rend(); ++it)
            if (double(it->start) <= pos) return it->step;
        return 1.0 / sr;
    }

    void dropSegmentsBefore(double pos) {
        while (segments.size() > 1 && double(segments[1].start) <= pos) segments.pop_front();
    }

    static void callback(ma_device *dev, void *out, const void *, ma_uint32 frames) {
        static_cast<Impl *>(dev->pUserData)->render(static_cast<float *>(out), int(frames));
    }

    /// The default output changed (headphones plugged in, AirPods connected): miniaudio follows it;
    /// the new device's latency is measured and the sound re-aligned with the picture.
    static void notification(const ma_device_notification *n) {
        if (n->type != ma_device_notification_type_rerouted) return;
        auto *self = static_cast<Impl *>(n->pDevice->pUserData);
        self->updateLatency();
        self->realign.store(true);
    }

    void render(float *out, int frames) {
        std::fill(out, out + size_t(frames) * 2, 0.0f);
        double now = hostNow();
        std::unique_lock<std::mutex> g(m);
        if (realign.exchange(false)) aligned = false;
        if (!active) return;
        float vol = volume.load();
        int o = 0;
        while (o < frames) {
            double avail = double(writeIdx) - readPos;
            if (avail < 2) break; // underrun: silence, aligned again when data arrives
            double step = stepAt(readPos);
            // Media time the picture shows when the next output frame is heard.
            double heardAt = now + latency.load() + double(o) / sr;
            double expected = clockAt(heardAt);
            double actual = mediaAt(readPos);
            double err = actual - expected; // > 0: the sound is ahead of the picture
            lastError.store(err);
            if (!aligned || std::fabs(err) > 0.12) {
                if (err > 0.0005) {
                    // Early: silence until the picture gets there.
                    int s = int(std::min<double>(frames - o, std::ceil(err / (step > 0 ? step : 1.0 / sr))));
                    o += std::max(s, 1);
                    aligned = o < frames;
                    continue;
                }
                if (err < -0.0005) {
                    // Late (start, seek, underrun): drop what the picture has already passed.
                    double drop = -err / step;
                    if (drop >= avail - 1) {
                        readPos = double(writeIdx) - 1;
                        dropSegmentsBefore(readPos);
                        break;
                    }
                    readPos += drop;
                    dropSegmentsBefore(readPos);
                    continue;
                }
                aligned = true;
            }
            // Steering: 20 ms ahead -> read 0.5 % slower (the limit), inaudible.
            double ratio = std::clamp(1.0 - err * 0.25, 0.995, 1.005);
            int chunk = std::min(frames - o, 256);
            for (int k = 0; k < chunk; k++) {
                if (readPos + 1 >= double(writeIdx)) break;
                uint64_t i = uint64_t(readPos);
                double f = readPos - double(i);
                size_t a = i % capacity, b = (i + 1) % capacity;
                out[2 * o] = float(ringL[a] + (ringL[b] - ringL[a]) * f) * vol;
                out[2 * o + 1] = float(ringR[a] + (ringR[b] - ringR[a]) * f) * vol;
                o++;
                readPos += ratio;
            }
            dropSegmentsBefore(readPos);
        }
        g.unlock();
        cv.notify_all();
    }

    void producerMain() {
        std::vector<float> l(4096), r(4096), tl, tr;
        int gen = -1;
        std::unique_ptr<Tempo> tempo;
        double tempoMedia = 0, tempoRate = 1;
        uint64_t tempoOut = 0;
        for (;;) {
            std::unique_lock<std::mutex> g(m);
            cv.wait(g, [&] {
                return quit || (active && (generation != gen || (!eof && double(writeIdx) - readPos < sr * 0.6)));
            });
            if (quit) return;
            if (generation != gen) {
                // New start: seek to where the picture will be once the sound can be heard.
                gen = generation;
                double t = clockAt(hostNow() + latency.load() + 0.03);
                double rt = rate;
                writeIdx = 0;
                readPos = 0;
                segments.clear();
                aligned = false;
                eof = false;
                g.unlock();
                decoder->seek(t); // before the start (sound delayed): the decoder starts at 0
                tempo.reset();
                tempoRate = rt;
                tempoOut = 0;
                tempoMedia = std::nan("");
                if (std::fabs(rt - 1) > 1e-6) tempo = std::make_unique<Tempo>(sr, rt);
                continue;
            }
            g.unlock();

            double pts = NAN;
            int n = decoder->read(l.data(), r.data(), int(l.size()), &pts);
            tl.clear();
            tr.clear();
            double media0 = pts;
            double step = 1.0 / sr;
            if (tempo && tempo->ok()) {
                if (std::isnan(tempoMedia) && !std::isnan(pts)) tempoMedia = pts;
                tempo->process(l.data(), r.data(), n, tl, tr);
                media0 = tempoMedia + double(tempoOut) * tempoRate / sr;
                step = tempoRate / sr;
                tempoOut += tl.size();
            } else if (n > 0) {
                tl.assign(l.begin(), l.begin() + n);
                tr.assign(r.begin(), r.begin() + n);
            }

            g.lock();
            if (generation != gen) continue;
            if (n <= 0) eof = true;
            if (tl.empty()) continue;
            if (std::isnan(media0)) media0 = segments.empty() ? 0 : mediaAt(double(writeIdx));
            uint64_t free = capacity - (writeIdx - uint64_t(readPos)) - 2;
            size_t count = std::min<size_t>(tl.size(), size_t(free));
            if (segments.empty() || std::fabs(mediaAt(double(writeIdx)) - media0) > step * 0.5 ||
                segments.back().step != step)
                segments.push_back({writeIdx, media0, step});
            for (size_t k = 0; k < count; k++) {
                ringL[(writeIdx + k) % capacity] = tl[k];
                ringR[(writeIdx + k) % capacity] = tr[k];
            }
            writeIdx += count;
        }
    }

    bool openDevice() {
        if (deviceOpen) return true;
        ma_device_config c = ma_device_config_init(ma_device_type_playback);
        c.playback.format = ma_format_f32;
        c.playback.channels = 2;
        c.sampleRate = ma_uint32(sr);
        c.dataCallback = &Impl::callback;
        c.notificationCallback = &Impl::notification;
        c.pUserData = this;
        c.performanceProfile = ma_performance_profile_low_latency;
        if (ma_device_init(nullptr, &c, &device) != MA_SUCCESS) return false;
        deviceOpen = true;
        updateLatency();
        return true;
    }

    /// Output latency: what the OS reports when it does (macOS: includes Bluetooth), otherwise the
    /// size of the output buffer.
    void updateLatency() {
        double l = platformOutputLatency();
        if (l <= 0 && deviceOpen)
            l = double(device.playback.internalPeriodSizeInFrames) * double(device.playback.internalPeriods) /
                double(std::max<ma_uint32>(device.playback.internalSampleRate, 1));
        if (l > 0) latency.store(std::clamp(l, 0.003, 1.0));
    }

    void startDevice() {
        if (!openDevice()) return;
        if (!deviceRunning && ma_device_start(&device) == MA_SUCCESS) deviceRunning = true;
    }
};

AudioPlayer::AudioPlayer(std::shared_ptr<AudioDecoder> decoder) : d_(std::make_unique<Impl>()) {
    d_->sr = std::max(decoder->sampleRate(), 8000);
    d_->decoder = std::move(decoder);
    d_->producer = std::thread([this] { d_->producerMain(); });
}

AudioPlayer::~AudioPlayer() {
    {
        std::lock_guard<std::mutex> g(d_->m);
        d_->quit = true;
        d_->active = false;
    }
    d_->cv.notify_all();
    if (d_->producer.joinable()) d_->producer.join();
    if (d_->deviceOpen) ma_device_uninit(&d_->device);
}

const AudioStreamInfo &AudioPlayer::info() const { return d_->decoder->info; }

void AudioPlayer::setClock(double anchorHost, double anchorMedia, double rate, double delay) {
    std::lock_guard<std::mutex> g(d_->m);
    d_->anchorHost = anchorHost;
    d_->anchorMedia = anchorMedia;
    d_->clockRate = rate;
    d_->delay = delay;
}

void AudioPlayer::start(double rate) {
    d_->startDevice();
    d_->updateLatency(); // the default output may have changed (headphones, Bluetooth)
    {
        std::lock_guard<std::mutex> g(d_->m);
        d_->rate = rate;
        d_->active = true;
        d_->generation += 1;
        d_->writeIdx = 0;
        d_->readPos = 0;
        d_->segments.clear();
        d_->aligned = false;
    }
    d_->cv.notify_all();
}

void AudioPlayer::stop() {
    {
        std::lock_guard<std::mutex> g(d_->m);
        d_->active = false;
        d_->generation += 1;
    }
    d_->cv.notify_all();
}

bool AudioPlayer::isActive() const {
    std::lock_guard<std::mutex> g(d_->m);
    return d_->active;
}

void AudioPlayer::setVolume(float v) { d_->volume.store(v); }

void AudioPlayer::prewarm() { d_->startDevice(); }

void AudioPlayer::releaseOutput() {
    if (isActive() || !d_->deviceRunning) return;
    ma_device_stop(&d_->device);
    d_->deviceRunning = false;
}

double AudioPlayer::lastError() const { return d_->lastError.load(); }
double AudioPlayer::outputLatency() const { return d_->latency.load(); }

} // namespace tp
