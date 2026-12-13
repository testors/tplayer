#include "Frame.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace tp {

DecodedFrame::DecodedFrame(int idx, VDImage *img, char pt, bool key, bool corrupt)
    : index(idx), image(img), pictType(pt), isKey(key), isCorrupt(corrupt),
      bytes(std::max<int64_t>(img->bytes, int64_t(img->width) * img->height)) {}

DecodedFrame::~DecodedFrame() { vd_image_free(image); }

const FrameSignature *DecodedFrame::signature() const {
    std::lock_guard<std::mutex> g(sigLock_);
    if (!sigDone_) {
        sig_ = FrameSignature::make(*image);
        sigDone_ = true;
    }
    return sig_ ? &*sig_ : nullptr;
}

float FrameSignature::difference(const FrameSignature &o) const {
    if (values.size() != o.values.size() || width != o.width || height != o.height)
        return std::numeric_limits<float>::infinity();
    float m = 0;
    for (size_t i = 0; i < values.size(); i++) m = std::max(m, std::fabs(values[i] - o.values[i]));
    return m;
}

namespace {
/// Block averages over every second pixel of every second row (plenty for averages, 4x faster).
template <class F>
std::vector<float> average(int w, int h, int gx, int gy, F sample) {
    std::vector<float> sum(size_t(gx * gy), 0), count(size_t(gx * gy), 0);
    std::vector<int> colBlock(static_cast<size_t>(w));
    for (int x = 0; x < w; x++) colBlock[x] = std::min(x * gx / w, gx - 1);
    for (int y = 0; y < h; y += 2) {
        int row = std::min(y * gy / h, gy - 1) * gx;
        for (int x = 0; x < w; x += 2) {
            int b = row + colBlock[x];
            sum[b] += sample(x, y);
            count[b] += 1;
        }
    }
    for (size_t i = 0; i < sum.size(); i++)
        if (count[i] > 0) sum[i] /= count[i];
    return sum;
}
} // namespace

std::optional<FrameSignature> FrameSignature::make(const VDImage &img) {
    int w = img.width, h = img.height;
    if (w < 8 || h < 8) return std::nullopt;
    FrameSignature s;
    s.width = w;
    s.height = h;
    if (img.format == VD_IMG_BGRA) {
        const uint8_t *base = img.data[0];
        int rb = img.linesize[0];
        auto y = average(w, h, lumaX, lumaY, [&](int x, int yy) {
            const uint8_t *p = base + yy * rb + x * 4;
            return 0.114f * p[0] + 0.587f * p[1] + 0.299f * p[2];
        });
        auto r = average(w, h, chromaX, chromaY, [&](int x, int yy) { return float(base[yy * rb + x * 4 + 2]); });
        auto b = average(w, h, chromaX, chromaY, [&](int x, int yy) { return float(base[yy * rb + x * 4]); });
        s.values = std::move(y);
        s.values.insert(s.values.end(), r.begin(), r.end());
        s.values.insert(s.values.end(), b.begin(), b.end());
        return s;
    }
    const uint8_t *yb = img.data[0], *cb = img.data[1];
    if (!yb || !cb) return std::nullopt;
    int yr = img.linesize[0], cr = img.linesize[1];
    int cw = (w + (1 << img.shift_x) - 1) >> img.shift_x, ch = (h + (1 << img.shift_y) - 1) >> img.shift_y;
    std::vector<float> luma, u, v;
    if (img.bits > 8) {
        // 10-bit data sits in the high bits of 16-bit words: / 256 gives the 8-bit scale.
        auto rd = [](const uint8_t *p) {
            uint16_t x;
            std::memcpy(&x, p, 2);
            return float(x) / 256;
        };
        luma = average(w, h, lumaX, lumaY, [&](int x, int y) { return rd(yb + y * yr + x * 2); });
        u = average(cw, ch, chromaX, chromaY, [&](int x, int y) { return rd(cb + y * cr + x * 4); });
        v = average(cw, ch, chromaX, chromaY, [&](int x, int y) { return rd(cb + y * cr + x * 4 + 2); });
    } else {
        luma = average(w, h, lumaX, lumaY, [&](int x, int y) { return float(yb[y * yr + x]); });
        u = average(cw, ch, chromaX, chromaY, [&](int x, int y) { return float(cb[y * cr + x * 2]); });
        v = average(cw, ch, chromaX, chromaY, [&](int x, int y) { return float(cb[y * cr + x * 2 + 1]); });
    }
    s.values = std::move(luma);
    s.values.insert(s.values.end(), u.begin(), u.end());
    s.values.insert(s.values.end(), v.begin(), v.end());
    return s;
}

namespace PixelProbe {

std::optional<Sample> sample(const VDImage &img, int x, int y) {
    if (x < 0 || y < 0 || x >= img.width || y >= img.height) return std::nullopt;
    Sample s;
    if (img.format == VD_IMG_BGRA) {
        const uint8_t *p = img.data[0] + y * img.linesize[0] + x * 4;
        s.r = p[2];
        s.g = p[1];
        s.b = p[0];
        s.a = p[3];
        return s;
    }
    s.ycbcr = true;
    int cx = x >> img.shift_x, cy = y >> img.shift_y;
    if (img.bits == 8) {
        s.y = img.data[0][y * img.linesize[0] + x];
        const uint8_t *c = img.data[1] + cy * img.linesize[1] + cx * 2;
        s.cb = c[0];
        s.cr = c[1];
        s.bits = 8;
    } else {
        uint16_t yv, c0, c1;
        std::memcpy(&yv, img.data[0] + y * img.linesize[0] + x * 2, 2);
        std::memcpy(&c0, img.data[1] + cy * img.linesize[1] + cx * 4, 2);
        std::memcpy(&c1, img.data[1] + cy * img.linesize[1] + cx * 4 + 2, 2);
        s.y = yv >> 6;
        s.cb = c0 >> 6;
        s.cr = c1 >> 6;
        s.bits = 10;
    }
    return s;
}

std::string formatName(const VDImage &img) {
    if (img.format == VD_IMG_BGRA) return "BGRA";
    std::string n;
    if (img.shift_x == 1 && img.shift_y == 1) n = img.bits > 8 ? "P010" : "NV12";
    else if (img.shift_x == 1) n = img.bits > 8 ? "P210" : "NV16";
    else n = img.bits > 8 ? "P410" : "NV24";
    return n + (img.full_range ? " (full range)" : " (video range)");
}

uint64_t hash(const VDImage &img) {
    int bpp = img.format == VD_IMG_BGRA ? 4 : (img.bits > 8 ? 2 : 1);
    size_t rowBytes = size_t(img.width) * bpp;
    uint64_t h = 0xcbf29ce484222325ULL;
    for (int row = 0; row < img.height; row++) {
        const uint8_t *p = img.data[0] + size_t(row) * img.linesize[0];
        size_t words = rowBytes / 8;
        for (size_t i = 0; i < words; i++) {
            uint64_t w;
            std::memcpy(&w, p + i * 8, 8);
            h = (h ^ w) * 0x100000001b3ULL;
        }
        for (size_t i = words * 8; i < rowBytes; i++) h = (h ^ uint64_t(p[i])) * 0x100000001b3ULL;
    }
    return h;
}

} // namespace PixelProbe

} // namespace tp
