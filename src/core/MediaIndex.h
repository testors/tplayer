#pragma once
// Exact presentation-order frame list built from a full packet scan.
// Frame numbers are ordinal (0-based) and therefore exact for VFR content as well.

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "vdecoder.h"

namespace tp {

constexpr int64_t kNoPts = INT64_MIN; // AV_NOPTS_VALUE

/// One presented frame, in presentation order.
struct FrameEntry {
    int64_t pts;
    int64_t dts;
    int64_t pos;
    int32_t size;
    bool isKey;
};

/// A keyframe packet the decoder can start from. Includes keyframes whose own picture is not
/// presented (edit-list trims), because later frames may still depend on them.
struct SeekPoint {
    int64_t pts;
    int64_t dts;
    /// Index of the first presented frame at or after this keyframe.
    int firstFrame;
};

class MediaIndex {
public:
    /// Indexes `count` packets (file order). With `limit`, a partial index of a file still being scanned:
    /// only frames and keyframes whose timestamp is below `limit` (see stableLimit), so that every frame
    /// number in it is already final.
    MediaIndex(const VDPacketInfo *packets, int64_t count, int tbNum, int tbDen, std::optional<double> frameRate,
               std::optional<int64_t> limit = std::nullopt);

    /// While scanning, after the first `count` packets of a file: a timestamp no later packet can fall
    /// below (decode timestamps only grow and pts >= dts), so the frames below it are numbered for good.
    /// kNoPts when there is none yet.
    static int64_t stableLimit(const VDPacketInfo *packets, int64_t count);

    /// False for a partial index: frames with a timestamp >= limitPts are not in it yet.
    bool complete = true;
    int64_t limitPts = INT64_MAX;

    std::vector<FrameEntry> frames;
    std::vector<int64_t> pts;
    std::vector<SeekPoint> seekPoints;
    /// Indices of presented keyframes (keyframe navigation, timeline ticks).
    std::vector<int> keyframes;
    double timeBase = 1.0 / 90000;
    int64_t firstPts = 0;
    double nominalFrameDuration = 1.0 / 30;

    int count() const { return int(frames.size()); }

    static int lowerBound(const std::vector<int64_t> &a, int64_t v);

    /// Seconds from the first frame.
    double time(int index) const;
    double ptsSeconds(int index) const;
    /// Display duration of a frame (distance to the next frame's pts).
    double duration(int index) const;
    double totalDuration() const;

    /// Maps a decoded frame to its frame number: by source packet position when available (exact
    /// even with duplicate timestamps), otherwise by pts.
    std::optional<int> frameIndex(int64_t pos, int64_t pts) const;
    /// Exact mapping of a pts to its frame number, tolerating sub-frame jitter.
    std::optional<int> frameIndexForPts(int64_t p) const;
    /// Last frame whose presentation time (seconds from the first frame) is <= t.
    int frameIndexAtTime(double t) const;
    /// Whether frameIndexAtTime(t) is final: always for a complete index; for a partial one, while t is
    /// before the first timestamp not indexed yet.
    bool coversTime(double t) const;
    /// Same frames under the same numbers as the start of `other` (a partial index and its complete one).
    bool isPrefixOf(const MediaIndex &other) const;
    /// The keyframe the decoder must start from to produce `index`.
    const SeekPoint &seekPoint(int index) const;
    std::optional<int> previousKeyframe(int before) const;
    std::optional<int> nextKeyframe(int after) const;

    struct GopStats {
        double average;
        int maximum;
    };
    GopStats gopStats() const { return gop_; }

    /// Subtitle time (ms on the subtitle timeline) at which frame i is shown. A positive delay shows
    /// the subtitles later.
    int64_t subtitleMs(int i, double origin, double delay) const;
    /// First frame shown at or after subtitle time ms (count() if there is none).
    int firstFrameAtSubtitleMs(int64_t ms, double origin, double delay) const;

private:
    bool hasPosMap_ = false;
    std::unordered_map<int64_t, int> posMap_;
    GopStats gop_{0, 0};
};

/// Maps decoded frames (in decoder output order) to frame numbers.
/// Several frames sharing one pts are numbered in decoder output order; missing pts fall back to the
/// packet position. Call reset() after every seek.
class FrameMapper {
public:
    explicit FrameMapper(const MediaIndex &index) : index_(&index) {}
    /// A grown version of the same index (the frames already numbered keep their numbers).
    void setIndex(const MediaIndex &index) { index_ = &index; }
    void reset(int floor = 0) {
        lastPts_ = kNoPts;
        dupCount_ = 0;
        floor_ = floor;
    }
    std::optional<int> map(int64_t pts, int64_t pos);

private:
    const MediaIndex *index_;
    int64_t lastPts_ = kNoPts;
    int dupCount_ = 0;
    int floor_ = 0;
};

} // namespace tp
