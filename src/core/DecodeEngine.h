#pragma once
// Background decoder that keeps the neighbourhood of the focus frame decoded.
//
//  * Frames are addressed by exact frame number (MediaIndex), never by approximate time.
//  * To produce frame N the decoder starts at the keyframe that precedes N in presentation order and
//    decodes forward; every frame on the way inside the retention window is cached, so stepping
//    backwards through a GOP costs one decode pass instead of one pass per step.
//  * If the decoder is already positioned before N in the same stretch, it continues instead of
//    seeking (cheap forward stepping and playback).
//  * While idle it prefetches around the focus, biased towards the direction of travel.

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "Frame.h"
#include "MediaIndex.h"
#include "VideoSource.h"

namespace tp {

struct EngineSnapshot {
    std::vector<std::pair<int, int>> cachedRanges; // closed ranges
    int cachedFrames = 0;
    int64_t cachedBytes = 0;
    int64_t budgetBytes = 0;
    int missingFrames = 0;
    int decodedFrames = 0;
    int seeks = 0;
    int unmatchedFrames = 0;
    bool busy = false;
};

/// Memory-budgeted frame cache. When over budget it evicts the frame farthest from the focus
/// (distance weighted by travel direction). Not thread safe: the engine guards it with its lock.
class FrameCache {
public:
    explicit FrameCache(int64_t budget) : budgetBytes(budget) {}
    int64_t budgetBytes;
    int64_t totalBytes = 0;
    int count() const { return int(frames_.size()); }
    FramePtr get(int i) const {
        auto it = frames_.find(i);
        return it == frames_.end() ? nullptr : it->second;
    }
    /// Inserts and evicts. Returns false if the new frame itself was the eviction victim.
    bool insert(FramePtr f, int focus, int direction);
    void remove(int i);
    void removeAll() {
        frames_.clear();
        totalBytes = 0;
    }
    void trim(int focus, int direction);
    std::vector<std::pair<int, int>> ranges() const;

private:
    std::map<int, FramePtr> frames_;
};

class DecodeEngine {
public:
    /// `post` runs a function on the UI thread (used for the coalesced update notification).
    DecodeEngine(std::shared_ptr<VideoSource> source, int64_t cacheBudgetBytes,
                 std::function<void(std::function<void()>)> post = {});
    ~DecodeEngine();

    std::shared_ptr<VideoSource> source;

    /// The index grew while the file is still being scanned (frames keep their numbers), or the scan
    /// finished. `renumbered`: the frames were numbered differently (a damaged file broke the partial
    /// index): the cache is dropped.
    void setIndex(std::shared_ptr<const MediaIndex> index, bool renumbered = false);

    /// Called on the UI thread (coalesced) whenever new frames were cached.
    std::function<void()> onUpdate;

    void start();
    void stop();

    void setFocus(int i, int direction, bool playing = false, double rate = 1);
    FramePtr frame(int i);
    bool isMissing(int i);
    /// Latest cached frame in (from, to] scanning from `to` back towards `from` (either direction).
    FramePtr nearestCached(int from, int to);
    /// Blocks until frame `i` is decoded or known to be undecodable (tools and tests).
    FramePtr waitForFrame(int i, double timeoutSeconds);
    int64_t budgetBytes();
    void setBudgetBytes(int64_t b);
    EngineSnapshot snapshot();
    void clearCache();

private:
    struct Windows {
        int retBack, retAhead, preBack, preAhead;
    };
    const MediaIndex &index() const { return *index_; } // lock held
    Windows windows() const;
    bool wanted(int i) const { return !cache_.get(i) && !missing_.count(i); }
    std::optional<int> nextTarget();
    void workerMain();
    void markMissing(int from, int toExclusive);
    int batchStart(int target);
    void decode(int target, int gen);
    void scheduleNotify();

    std::mutex m_;
    std::condition_variable cv_;
    std::thread worker_;
    std::function<void(std::function<void()>)> post_;

    // Shared state (guarded by m_).
    std::shared_ptr<const MediaIndex> index_;
    bool renumbered_ = false;
    int focus_ = 0;
    int direction_ = 1;
    bool playing_ = false;
    double playRate_ = 1;
    int generation_ = 0;
    FrameCache cache_;
    std::set<int> missing_;
    bool stopped_ = false;
    bool started_ = false;
    int64_t frameBytes_;
    int prefetchBlockedGeneration_ = -1;
    bool notifyScheduled_ = false;
    bool busy_ = false;
    int decodedCount_ = 0;
    int seekCount_ = 0;
    int unmatchedCount_ = 0;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);

    // Worker-only state.
    std::shared_ptr<const MediaIndex> workerIndex_; // the one mapper_ uses
    std::optional<int> decPos_;
    bool decEOF_ = false;
    int64_t seekFloorPts_ = 0;
    FrameMapper mapper_;
};

} // namespace tp
