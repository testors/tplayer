#include "DecodeEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>

#if defined(__APPLE__)
#include <pthread/qos.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

namespace tp {

// MARK: FrameCache

bool FrameCache::insert(FramePtr f, int focus, int direction) {
    auto it = frames_.find(f->index);
    if (it != frames_.end()) totalBytes -= it->second->bytes;
    int idx = f->index;
    totalBytes += f->bytes;
    frames_[idx] = std::move(f);
    bool keptNew = true;
    while (totalBytes > budgetBytes && frames_.size() > 1) {
        int lo = frames_.begin()->first, hi = frames_.rbegin()->first;
        // Frames behind the direction of travel are cheaper to lose.
        double wBack = direction >= 0 ? 1.3 : 1.0;
        double wFwd = direction >= 0 ? 1.0 : 1.3;
        double dLo = double(focus - lo) * wBack;
        double dHi = double(hi - focus) * wFwd;
        int victim;
        if (lo == focus) victim = hi;
        else if (hi == focus) victim = lo;
        else victim = dLo >= dHi ? lo : hi;
        if (victim == idx) keptNew = false;
        remove(victim);
    }
    return keptNew;
}

void FrameCache::remove(int i) {
    auto it = frames_.find(i);
    if (it == frames_.end()) return;
    totalBytes -= it->second->bytes;
    frames_.erase(it);
}

void FrameCache::trim(int focus, int /*direction*/) {
    while (totalBytes > budgetBytes && frames_.size() > 1) {
        int lo = frames_.begin()->first, hi = frames_.rbegin()->first;
        remove(std::abs(focus - lo) >= std::abs(hi - focus) ? lo : hi);
    }
}

std::vector<std::pair<int, int>> FrameCache::ranges() const {
    std::vector<std::pair<int, int>> out;
    if (frames_.empty()) return out;
    int start = frames_.begin()->first, prev = start;
    for (auto it = std::next(frames_.begin()); it != frames_.end(); ++it) {
        if (it->first != prev + 1) {
            out.emplace_back(start, prev);
            start = it->first;
        }
        prev = it->first;
    }
    out.emplace_back(start, prev);
    return out;
}

// MARK: Engine

DecodeEngine::DecodeEngine(std::shared_ptr<VideoSource> src, int64_t budget,
                           std::function<void(std::function<void()>)> post)
    : source(std::move(src)), post_(std::move(post)), index_(source->index), cache_(budget), workerIndex_(index_),
      mapper_(*index_) {
    int64_t w = std::max(source->info.width, 16), h = std::max(source->info.height, 16);
    const std::string &pf = source->info.pixelFormat;
    int bpp = pf.find("10") != std::string::npos || pf.find("12") != std::string::npos ? 3 : 2;
    frameBytes_ = w * h * bpp;
}

DecodeEngine::~DecodeEngine() {
    stop();
    if (worker_.joinable()) worker_.join();
}

void DecodeEngine::start() {
    std::lock_guard<std::mutex> g(m_);
    if (started_) return;
    started_ = true;
    worker_ = std::thread([this] { workerMain(); });
}

void DecodeEngine::stop() {
    std::lock_guard<std::mutex> g(m_);
    stopped_ = true;
    *alive_ = false;
    generation_ += 1;
    cv_.notify_all();
}

void DecodeEngine::setIndex(std::shared_ptr<const MediaIndex> idx, bool renumbered) {
    std::lock_guard<std::mutex> g(m_);
    index_ = std::move(idx);
    if (renumbered) {
        cache_.removeAll();
        missing_.clear();
        renumbered_ = true;
    }
    focus_ = std::clamp(focus_, 0, index_->count() - 1);
    generation_ += 1; // new frames to prefetch
    cv_.notify_all();
}

void DecodeEngine::setFocus(int i, int d, bool p, double rate) {
    std::lock_guard<std::mutex> g(m_);
    int c = std::clamp(i, 0, index().count() - 1);
    int nd = d == 0 ? direction_ : (d > 0 ? 1 : -1);
    if (c != focus_ || nd != direction_ || p != playing_ || rate != playRate_) {
        focus_ = c;
        direction_ = nd;
        playing_ = p;
        playRate_ = rate;
        generation_ += 1;
        cv_.notify_all();
    }
}

FramePtr DecodeEngine::frame(int i) {
    std::lock_guard<std::mutex> g(m_);
    return cache_.get(i);
}

bool DecodeEngine::isMissing(int i) {
    std::lock_guard<std::mutex> g(m_);
    return missing_.count(i) > 0;
}

FramePtr DecodeEngine::nearestCached(int from, int to) {
    std::lock_guard<std::mutex> g(m_);
    if (from == to) return cache_.get(to);
    int step = to > from ? -1 : 1;
    for (int i = to; i != from; i += step)
        if (auto f = cache_.get(i)) return f;
    return nullptr;
}

FramePtr DecodeEngine::waitForFrame(int i, double timeout) {
    auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeout);
    std::unique_lock<std::mutex> g(m_);
    while (!cache_.get(i) && !missing_.count(i)) {
        if (cv_.wait_until(g, deadline) == std::cv_status::timeout) break;
    }
    return cache_.get(i);
}

int64_t DecodeEngine::budgetBytes() {
    std::lock_guard<std::mutex> g(m_);
    return cache_.budgetBytes;
}

void DecodeEngine::setBudgetBytes(int64_t b) {
    std::lock_guard<std::mutex> g(m_);
    cache_.budgetBytes = std::max<int64_t>(b, int64_t(64) << 20);
    cache_.trim(focus_, direction_);
    generation_ += 1;
    cv_.notify_all();
}

EngineSnapshot DecodeEngine::snapshot() {
    std::lock_guard<std::mutex> g(m_);
    EngineSnapshot s;
    s.cachedRanges = cache_.ranges();
    s.cachedFrames = cache_.count();
    s.cachedBytes = cache_.totalBytes;
    s.budgetBytes = cache_.budgetBytes;
    s.missingFrames = int(missing_.size());
    s.decodedFrames = decodedCount_;
    s.seeks = seekCount_;
    s.unmatchedFrames = unmatchedCount_;
    s.busy = busy_;
    return s;
}

void DecodeEngine::clearCache() {
    std::lock_guard<std::mutex> g(m_);
    cache_.removeAll();
    missing_.clear();
    generation_ += 1;
    cv_.notify_all();
}

// MARK: Planning (lock held)

DecodeEngine::Windows DecodeEngine::windows() const {
    const MediaIndex &idx = index();
    int n = int(std::max<int64_t>(4, cache_.budgetBytes / std::max<int64_t>(frameBytes_, 1)));
    double fps = 1.0 / std::max(idx.nominalFrameDuration, 1e-4);
    int gop = idx.gopStats().maximum;
    int retBack = direction_ >= 0 ? n * 45 / 100 : n * 55 / 100;
    int retAhead = n - retBack - 1;
    int preBack, preAhead;
    double rate = std::max(std::fabs(playRate_), 1.0);
    if (playing_ && direction_ > 0) {
        preAhead = int(fps * 2 * rate) + 8;
        preBack = 0;
    } else if (playing_) {
        preBack = std::max(int(fps * 3 * rate), std::min(gop, int(fps * 10))) + 8;
        preAhead = 0;
    } else if (direction_ >= 0) {
        preAhead = std::max(int(fps * 1.5), 30);
        preBack = std::max(int(fps * 1), 30);
    } else {
        preBack = std::max(int(fps * 3), 60);
        preAhead = std::max(int(fps * 0.5), 15);
    }
    preBack = std::min(preBack, retBack * 9 / 10);
    preAhead = std::min(preAhead, retAhead * 9 / 10);
    return {retBack, retAhead, preBack, preAhead};
}

std::optional<int> DecodeEngine::nextTarget() {
    int n = index().count();
    if (wanted(focus_)) return focus_;
    if (prefetchBlockedGeneration_ == generation_) return std::nullopt;
    Windows w = windows();
    double fw = direction_ >= 0 ? 1 : 2.5;
    double bw = direction_ >= 0 ? 2.5 : 1;
    int fd = 1, bd = 1;
    const double inf = std::numeric_limits<double>::infinity();
    while (fd <= w.preAhead || bd <= w.preBack) {
        double fs = fd <= w.preAhead ? double(fd) * fw : inf;
        double bs = bd <= w.preBack ? double(bd) * bw : inf;
        if (fs <= bs) {
            int c = focus_ + fd;
            fd += 1;
            if (c >= n) {
                fd = w.preAhead + 1;
                continue;
            }
            if (wanted(c)) return c;
        } else {
            int c = focus_ - bd;
            bd += 1;
            if (c < 0) {
                bd = w.preBack + 1;
                continue;
            }
            if (wanted(c)) return c;
        }
    }
    return std::nullopt;
}

// MARK: Worker

void DecodeEngine::workerMain() {
    // The picture the user is waiting for: run at interactive priority (and escape App Nap on macOS).
#if defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#elif defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
    for (;;) {
        std::unique_lock<std::mutex> g(m_);
        std::optional<int> target;
        while (!stopped_) {
            target = nextTarget();
            if (target) break;
            busy_ = false;
            cv_.wait(g);
        }
        if (stopped_) break;
        busy_ = true;
        int gen = generation_;
        g.unlock();
        decode(*target, gen);
    }
}

void DecodeEngine::markMissing(int from, int toExclusive) {
    for (int m = from; m < toExclusive; m++)
        if (!cache_.get(m)) missing_.insert(m);
}

int DecodeEngine::batchStart(int target) {
    std::lock_guard<std::mutex> g(m_);
    if (target == focus_ || direction_ >= 0) return target;
    int limit = std::max(0, target - 48);
    int j = target;
    while (j > limit && wanted(j - 1)) j -= 1;
    return j;
}

void DecodeEngine::decode(int target, int gen) {
    VDDecoder *dec = source->decoder;
    {
        std::lock_guard<std::mutex> g(m_);
        if (workerIndex_ != index_) {
            workerIndex_ = index_;
            mapper_.setIndex(*workerIndex_);
        }
        if (renumbered_) {
            renumbered_ = false;
            decPos_.reset();
        }
    }
    const MediaIndex &idx = *workerIndex_;
    SeekPoint sp = idx.seekPoint(target);
    int bs = batchStart(target);
    if (bs < target) {
        // Backward prefetch with short GOPs (all-intra codecs): start a few keyframes earlier so one
        // pass fills a batch of frames instead of seeking once per frame.
        SeekPoint earlier = idx.seekPoint(bs);
        if (earlier.firstFrame < sp.firstFrame && sp.firstFrame - earlier.firstFrame <= 48) sp = earlier;
    }
    bool canContinue = decPos_ && !decEOF_ && *decPos_ < target && *decPos_ >= sp.firstFrame - 2;
    if (!canContinue) {
        int r = vd_seek_keyframe(dec, sp.pts, sp.dts);
        decPos_ = sp.firstFrame - 1;
        decEOF_ = false;
        seekFloorPts_ = sp.pts;
        mapper_.reset(sp.firstFrame);
        std::unique_lock<std::mutex> g(m_);
        seekCount_ += 1;
        if (r < 0) {
            markMissing(target, target + 1);
            cv_.notify_all();
            g.unlock();
            decPos_.reset();
            return;
        }
    }

    const int64_t targetPts = idx.pts[target];
    for (;;) {
        VDFrameInfo info;
        VDImage *img = nullptr;
        int r = vd_decode_next(dec, &info, &img);
        if (r <= 0) {
            // End of stream (0) or a persistent decoder error: whatever was not produced up to the
            // target cannot be decoded from this position.
            int from = (decPos_ ? *decPos_ : target - 1) + 1;
            {
                std::lock_guard<std::mutex> g(m_);
                if (from <= target) markMissing(from, target + 1);
                cv_.notify_all();
            }
            if (r == 0) decEOF_ = true;
            else decPos_.reset();
            scheduleNotify();
            return;
        }
        if (!img) continue;
        if (info.pts < seekFloorPts_) { // leading pictures of the keyframe we started from
            vd_image_free(img);
            continue;
        }

        std::unique_lock<std::mutex> g(m_);
        decodedCount_ += 1;
        std::optional<int> mapped = mapper_.map(info.pts, info.pos);
        if (!mapped && !idx.complete && info.pts != kNoPts && info.pts >= idx.limitPts) {
            // Past the part indexed so far, so the target was skipped by the decoder. This frame has no
            // number yet and is dropped: restart from a keyframe next time (continuing would take the
            // dropped frame for an undecodable one).
            markMissing(target, target + 1);
            cv_.notify_all();
            g.unlock();
            vd_image_free(img);
            decPos_.reset();
            scheduleNotify();
            return;
        }
        if (!mapped) {
            unmatchedCount_ += 1;
            g.unlock();
            vd_image_free(img);
            continue;
        }
        int i = *mapped;
        int prev = decPos_ ? *decPos_ : i - 1;
        if (i <= prev) {
            // Out of order relative to the index (only possible with duplicate timestamps): keep it
            // if still needed, but do not move the decode position backwards.
            if (cache_.get(i)) {
                g.unlock();
                vd_image_free(img);
                continue;
            }
            missing_.erase(i);
        } else {
            if (i > prev + 1) {
                // Frames skipped by the decoder. Frames sharing this pts may still follow.
                int64_t p = idx.pts[i];
                for (int m = prev + 1; m < i; m++)
                    if (idx.pts[m] < p && !cache_.get(m)) missing_.insert(m);
            }
            decPos_ = i;
        }

        auto frame = std::make_shared<DecodedFrame>(i, img, char(info.pict_type), info.key != 0, info.corrupt != 0);
        if (frameBytes_ < frame->bytes) frameBytes_ = frame->bytes;
        Windows w = windows();
        bool keep = i == focus_ || (i >= focus_ - w.retBack && i <= focus_ + w.retAhead);
        if (keep) {
            bool kept = cache_.insert(frame, focus_, direction_);
            if (!kept && i == target) prefetchBlockedGeneration_ = generation_;
        } else if (i == target) {
            prefetchBlockedGeneration_ = generation_;
        }
        // Done once the target was produced, or once the decoder moved past its timestamp (frames
        // sharing the target's pts may arrive after a higher frame number).
        bool done = i == target || cache_.get(target) != nullptr;
        if (!done && i > target && idx.pts[i] > targetPts) {
            markMissing(target, target + 1);
            done = true;
        }
        bool changed = generation_ != gen;
        cv_.notify_all();
        g.unlock();
        if (keep) scheduleNotify();
        if (done || changed) return;
    }
}

void DecodeEngine::scheduleNotify() {
    {
        std::lock_guard<std::mutex> g(m_);
        if (notifyScheduled_ || !post_) return;
        notifyScheduled_ = true;
    }
    std::weak_ptr<bool> alive = alive_;
    post_([this, alive] {
        auto a = alive.lock();
        if (!a || !*a) return;
        {
            std::lock_guard<std::mutex> g(m_);
            notifyScheduled_ = false;
        }
        if (onUpdate) onUpdate();
    });
}

} // namespace tp
