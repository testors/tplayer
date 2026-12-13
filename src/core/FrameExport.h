#pragma once
// Converting decoded pictures to RGB for export (PNG files, the clipboard, screenshots) and for the
// software renderer.

#include <cstdint>
#include <string>
#include <vector>

#include "vdecoder.h"

namespace tp {

/// Packed RGB, 8 bits (3 bytes per pixel) or 16 bits per channel (6 bytes, big endian).
struct RGBImage {
    int width = 0, height = 0;
    bool sixteenBit = false;
    std::vector<uint8_t> data;
    bool empty() const { return data.empty(); }
};

/// The picture at its display size (sample aspect applied), Y'CbCr converted with the stream's matrix
/// and range only (no colour management). sixteenBit keeps >8-bit sources exact.
RGBImage frameToRGB(const VDImage &img, double sampleAspect, bool sixteenBit);
/// PNG file contents (16-bit PNG for 16-bit images).
std::vector<uint8_t> encodePNG(const RGBImage &img);
/// PNG of a premultiplied BGRA bitmap (subtitle renders), alpha kept.
std::vector<uint8_t> encodePNGFromBGRA(const uint8_t *bgra, int width, int height, int stride);
bool writeFile(const std::string &path, const std::vector<uint8_t> &data, std::string *error);

/// Scales a picture into a BGRA destination (software renderer): the part of the picture that
/// lands in the destination rectangle (dx, dy, dw, dh may extend beyond the buffer; it is clipped).
/// nearest: pixel replication (zoomed in). brightness multiplies the result (dimmed picture).
void scaleFrameToBGRA(const VDImage &img, uint8_t *dst, int dstWidth, int dstHeight, int dstStride, double dx,
                      double dy, double dw, double dh, bool nearest, float brightness);

} // namespace tp
