#include "MediaIndex.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numeric>

namespace tp {

int64_t MediaIndex::stableLimit(const VDPacketInfo *packets, int64_t count) {
    // The smallest decode timestamp of the last packets, not just the last one: a little slack for
    // streams whose dts is not strictly increasing.
    constexpr int64_t kWindow = 32;
    int64_t limit = kNoPts;
    for (int64_t n = std::max<int64_t>(0, count - kWindow); n < count; n++) {
        const VDPacketInfo &p = packets[n];
        int64_t t = p.dts != kNoPts ? p.dts : p.pts;
        if (t == kNoPts) continue;
        if (limit == kNoPts || t < limit) limit = t;
    }
    return limit;
}

MediaIndex::MediaIndex(const VDPacketInfo *packets, int64_t count, int tbNum, int tbDen,
                       std::optional<double> frameRate, std::optional<int64_t> limit) {
    timeBase = tbDen > 0 ? double(tbNum) / double(tbDen) : 1.0 / 90000;
    if (limit) {
        complete = false;
        limitPts = *limit;
    }

    struct Key {
        int64_t pts, dts, pos;
        bool presented;
    };
    std::vector<FrameEntry> presented;
    presented.reserve(size_t(count));
    std::vector<Key> keys;
    for (int64_t n = 0; n < count; n++) {
        const VDPacketInfo &p = packets[n];
        // Ordering timestamp: pts, or dts when the container has no pts.
        int64_t t;
        if (p.pts != kNoPts) t = p.pts;
        else if (p.dts != kNoPts) t = p.dts;
        else continue;
        if (t >= limitPts) continue; // not final yet (partial index)
        bool isKey = (p.flags & VD_PKT_KEY) != 0;
        bool discard = (p.flags & VD_PKT_DISCARD) != 0;
        if (isKey) keys.push_back({t, p.dts, p.pos, !discard});
        if (discard) continue;
        presented.push_back({t, p.dts, p.pos, p.size, isKey});
    }
    // Stable sort by presentation timestamp (decode order breaks ties).
    std::vector<int> order(presented.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return presented[a].pts < presented[b].pts; });
    frames.reserve(order.size());
    for (int i : order) frames.push_back(presented[i]);
    pts.reserve(frames.size());
    for (auto &f : frames) pts.push_back(f.pts);
    firstPts = frames.empty() ? 0 : frames.front().pts;
    for (int i = 0; i < int(frames.size()); i++)
        if (frames[i].isKey) keyframes.push_back(i);

    hasPosMap_ = true;
    posMap_.reserve(frames.size());
    for (int i = 0; i < int(frames.size()); i++) {
        const auto &f = frames[i];
        if (f.pos < 0 || posMap_.count(f.pos)) {
            hasPosMap_ = false;
            posMap_.clear();
            break;
        }
        posMap_[f.pos] = i;
    }

    std::stable_sort(keys.begin(), keys.end(), [](const Key &a, const Key &b) { return a.pts < b.pts; });
    seekPoints.reserve(keys.size());
    for (const auto &k : keys) {
        if (!seekPoints.empty() && seekPoints.back().pts == k.pts) continue;
        // A presented keyframe starts exactly at its own frame number (which can differ from the
        // first frame with its pts when timestamps are duplicated).
        int first = lowerBound(pts, k.pts);
        if (k.presented && k.pos >= 0 && hasPosMap_) {
            auto it = posMap_.find(k.pos);
            if (it != posMap_.end()) first = it->second;
        }
        seekPoints.push_back({k.pts, k.dts, first});
    }
    if (seekPoints.empty() && !frames.empty()) {
        // No keyframe flags at all (some raw streams): decode from the start.
        seekPoints.push_back({frames[0].pts, frames[0].dts, 0});
    }

    if (frameRate && *frameRate > 0) {
        nominalFrameDuration = 1.0 / *frameRate;
    } else if (frames.size() > 1) {
        nominalFrameDuration = double(pts.back() - pts.front()) * timeBase / double(frames.size() - 1);
    } else {
        nominalFrameDuration = 1.0 / 30;
    }

    // Average and maximum keyframe distance in frames.
    if (seekPoints.size() > 1) {
        int maxGap = 0;
        for (size_t i = 1; i < seekPoints.size(); i++)
            maxGap = std::max(maxGap, seekPoints[i].firstFrame - seekPoints[i - 1].firstFrame);
        maxGap = std::max(maxGap, int(frames.size()) - seekPoints.back().firstFrame);
        gop_ = {double(frames.size()) / double(seekPoints.size()), maxGap};
    } else {
        gop_ = {double(frames.size()), int(frames.size())};
    }
}

int MediaIndex::lowerBound(const std::vector<int64_t> &a, int64_t v) {
    return int(std::lower_bound(a.begin(), a.end(), v) - a.begin());
}

double MediaIndex::time(int index) const {
    if (pts.empty()) return 0;
    int i = std::clamp(index, 0, int(pts.size()) - 1);
    return double(pts[i] - firstPts) * timeBase;
}

double MediaIndex::ptsSeconds(int index) const {
    if (pts.empty()) return 0;
    return double(pts[std::clamp(index, 0, int(pts.size()) - 1)]) * timeBase;
}

double MediaIndex::duration(int index) const {
    if (index < 0 || index + 1 >= int(pts.size())) return nominalFrameDuration;
    return double(pts[index + 1] - pts[index]) * timeBase;
}

double MediaIndex::totalDuration() const {
    if (pts.empty()) return 0;
    return double(pts.back() - firstPts) * timeBase + duration(int(pts.size()) - 1);
}

std::optional<int> MediaIndex::frameIndex(int64_t pos, int64_t p) const {
    if (pos >= 0 && hasPosMap_) {
        auto it = posMap_.find(pos);
        if (it != posMap_.end()) return it->second;
    }
    return frameIndexForPts(p);
}

std::optional<int> MediaIndex::frameIndexForPts(int64_t p) const {
    // A frame without any timestamp is not "nearest" to anything (and p - INT64_MIN overflows).
    if (pts.empty() || p == kNoPts) return std::nullopt;
    int i = lowerBound(pts, p);
    if (i < int(pts.size()) && pts[i] == p) return i;
    int best = -1;
    int64_t bestDist = INT64_MAX;
    for (int c : {i - 1, i}) {
        if (c < 0 || c >= int(pts.size())) continue;
        int64_t d = std::llabs(pts[c] - p);
        if (d < bestDist) {
            bestDist = d;
            best = c;
        }
    }
    if (best < 0) return std::nullopt;
    int64_t prevGap = best > 0 ? pts[best] - pts[best - 1] : INT64_MAX;
    int64_t nextGap = best + 1 < int(pts.size()) ? pts[best + 1] - pts[best] : INT64_MAX;
    int64_t gap = std::min(prevGap, nextGap);
    if (gap != INT64_MAX && bestDist < gap - bestDist) return best; // closer than half a frame
    return std::nullopt;
}

int MediaIndex::frameIndexAtTime(double t) const {
    if (pts.empty()) return 0;
    // Small epsilon so that typing an exact frame time (e.g. "1.0s" at 30 fps) is not floored to the
    // previous frame by floating point error.
    int64_t target = firstPts + int64_t(std::floor(t / timeBase + 1e-6));
    int i = lowerBound(pts, target + 1) - 1;
    return std::clamp(i, 0, int(pts.size()) - 1);
}

bool MediaIndex::coversTime(double t) const {
    if (complete) return true;
    return firstPts + int64_t(std::floor(t / timeBase + 1e-6)) < limitPts;
}

bool MediaIndex::isPrefixOf(const MediaIndex &other) const {
    if (count() > other.count()) return false;
    for (int i = 0; i < count(); i++) {
        const FrameEntry &a = frames[size_t(i)], &b = other.frames[size_t(i)];
        if (a.pts != b.pts || a.pos != b.pos || a.isKey != b.isKey) return false;
    }
    return true;
}

const SeekPoint &MediaIndex::seekPoint(int index) const {
    int lo = 0, hi = int(seekPoints.size());
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (seekPoints[mid].firstFrame <= index) lo = mid + 1;
        else hi = mid;
    }
    return seekPoints[std::max(lo - 1, 0)];
}

std::optional<int> MediaIndex::previousKeyframe(int before) const {
    auto it = std::lower_bound(keyframes.begin(), keyframes.end(), before);
    if (it == keyframes.begin()) return std::nullopt;
    return *(it - 1);
}

std::optional<int> MediaIndex::nextKeyframe(int after) const {
    auto it = std::upper_bound(keyframes.begin(), keyframes.end(), after);
    if (it == keyframes.end()) return std::nullopt;
    return *it;
}

int64_t MediaIndex::subtitleMs(int i, double origin, double delay) const {
    return int64_t(std::llround((ptsSeconds(i) - origin - delay) * 1000));
}

int MediaIndex::firstFrameAtSubtitleMs(int64_t ms, double origin, double delay) const {
    int lo = 0, hi = count();
    while (lo < hi) {
        int mid = (lo + hi) >> 1;
        if (subtitleMs(mid, origin, delay) < ms) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

std::optional<int> FrameMapper::map(int64_t p, int64_t pos) {
    const auto &a = index_->pts;
    int lo = MediaIndex::lowerBound(a, p);
    if (p != kNoPts && lo < int(a.size()) && a[lo] == p) {
        if (p == lastPts_) dupCount_ += 1;
        else {
            lastPts_ = p;
            dupCount_ = 0;
        }
        if (lo + 1 >= int(a.size()) || a[lo + 1] != p) return lo;
        int hi = MediaIndex::lowerBound(a, p + 1);
        return std::min(std::max(lo, floor_) + dupCount_, hi - 1);
    }
    return index_->frameIndex(pos, p);
}

} // namespace tp
