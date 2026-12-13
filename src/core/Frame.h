#pragma once
// Decoded frames, the picture fingerprint used for "same drawing?" checks and raw pixel access.

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "vdecoder.h"

namespace tp {

/// Coarse picture fingerprint: average of a 64 x 36 grid of luma blocks plus 32 x 18 grids of Cb
/// and Cr. Compression noise averages out, a small real change (a mouth, an eye) moves its block.
struct FrameSignature {
    static constexpr int lumaX = 64, lumaY = 36, chromaX = 32, chromaY = 18;
    /// Default tolerance: compression noise moves block averages by a few tenths of a level.
    static constexpr float threshold = 1.5f;

    std::vector<float> values; // 8-bit scale: luma blocks, then Cb, then Cr
    int width = 0, height = 0;

    /// Largest block difference (8-bit levels); infinity when the pictures are not comparable.
    float difference(const FrameSignature &o) const;
    bool isSamePicture(const FrameSignature &o, float t = threshold) const { return difference(o) <= t; }

    static std::optional<FrameSignature> make(const VDImage &img);
};

class DecodedFrame {
public:
    DecodedFrame(int index, VDImage *image, char pictType, bool isKey, bool isCorrupt);
    ~DecodedFrame();
    DecodedFrame(const DecodedFrame &) = delete;
    DecodedFrame &operator=(const DecodedFrame &) = delete;

    const int index;
    VDImage *const image;
    const char pictType;
    const bool isKey;
    const bool isCorrupt;
    const int64_t bytes;

    /// Fingerprint of the picture (computed once, on first use; thread safe).
    const FrameSignature *signature() const;

private:
    mutable std::mutex sigLock_;
    mutable bool sigDone_ = false;
    mutable std::optional<FrameSignature> sig_;
};

using FramePtr = std::shared_ptr<DecodedFrame>;

namespace PixelProbe {
struct Sample {
    bool ycbcr = false;
    int y = 0, cb = 0, cr = 0, bits = 8; // ycbcr
    int r = 0, g = 0, b = 0, a = 0;      // bgra
};
/// Sample at (x, y) in image coordinates (origin top-left).
std::optional<Sample> sample(const VDImage &img, int x, int y);
/// "NV12 (video range)", "P010 (full range)", "BGRA"
std::string formatName(const VDImage &img);
/// 64-bit FNV hash of the first plane's visible bytes.
uint64_t hash(const VDImage &img);
} // namespace PixelProbe

} // namespace tp
