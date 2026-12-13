#include "FrameExport.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "Util.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace tp {

static AVPixelFormat sourceFormat(const VDImage &img) {
    bool wide = img.format == VD_IMG_BIPLANAR && img.bits > 8;
    if (img.format == VD_IMG_BGRA) return AV_PIX_FMT_BGRA;
    if (img.shift_x == 1 && img.shift_y == 1) return wide ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
    if (img.shift_x == 1) return wide ? AV_PIX_FMT_P210LE : AV_PIX_FMT_NV16;
    return wide ? AV_PIX_FMT_P410LE : AV_PIX_FMT_NV24;
}

static void setColorspace(SwsContext *sws, const VDImage &img) {
    if (img.format != VD_IMG_BIPLANAR) return;
    int cs = img.matrix;
    if (cs == AVCOL_SPC_BT2020_CL) cs = AVCOL_SPC_BT2020_NCL;
    sws_setColorspaceDetails(sws, sws_getCoefficients(cs), img.full_range, sws_getCoefficients(SWS_CS_DEFAULT), 1, 0,
                             1 << 16, 1 << 16);
}

RGBImage frameToRGB(const VDImage &img, double sampleAspect, bool sixteenBit) {
    RGBImage out;
    int w = img.width, h = img.height;
    int ow = std::fabs(sampleAspect - 1) > 1e-6 ? std::max(1, int(std::lround(w * sampleAspect))) : w;
    AVPixelFormat dst = sixteenBit ? AV_PIX_FMT_RGB48BE : AV_PIX_FMT_RGB24;
    SwsContext *sws = sws_getContext(w, h, sourceFormat(img), ow, h, dst,
                                     SWS_BICUBIC | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT, nullptr, nullptr, nullptr);
    if (!sws) return out;
    setColorspace(sws, img);
    out.width = ow;
    out.height = h;
    out.sixteenBit = sixteenBit;
    int bpp = sixteenBit ? 6 : 3;
    out.data.resize(size_t(ow) * size_t(h) * size_t(bpp));
    const uint8_t *sd[4] = {img.data[0], img.data[1], nullptr, nullptr};
    int sl[4] = {img.linesize[0], img.linesize[1], 0, 0};
    uint8_t *dd[4] = {out.data.data(), nullptr, nullptr, nullptr};
    int dl[4] = {ow * bpp, 0, 0, 0};
    sws_scale(sws, sd, sl, 0, h, dd, dl);
    sws_freeContext(sws);
    return out;
}

static std::vector<uint8_t> encodeWith(AVPixelFormat fmt, int w, int h, const uint8_t *data, int stride) {
    std::vector<uint8_t> out;
    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    if (!codec) return out;
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return out;
    ctx->width = w;
    ctx->height = h;
    ctx->pix_fmt = fmt;
    ctx->time_base = AVRational{1, 25};
    AVFrame *f = av_frame_alloc();
    AVPacket *pkt = av_packet_alloc();
    if (f && pkt && avcodec_open2(ctx, codec, nullptr) >= 0) {
        f->format = fmt;
        f->width = w;
        f->height = h;
        f->data[0] = const_cast<uint8_t *>(data);
        f->linesize[0] = stride;
        if (avcodec_send_frame(ctx, f) >= 0 && avcodec_send_frame(ctx, nullptr) >= 0 &&
            avcodec_receive_packet(ctx, pkt) >= 0)
            out.assign(pkt->data, pkt->data + pkt->size);
    }
    av_packet_free(&pkt);
    av_frame_free(&f);
    avcodec_free_context(&ctx);
    return out;
}

std::vector<uint8_t> encodePNG(const RGBImage &img) {
    if (img.empty()) return {};
    return encodeWith(img.sixteenBit ? AV_PIX_FMT_RGB48BE : AV_PIX_FMT_RGB24, img.width, img.height, img.data.data(),
                      img.width * (img.sixteenBit ? 6 : 3));
}

std::vector<uint8_t> encodePNGFromBGRA(const uint8_t *bgra, int width, int height, int stride) {
    // Un-premultiply into straight RGBA.
    std::vector<uint8_t> rgba(size_t(width) * size_t(height) * 4);
    for (int y = 0; y < height; y++) {
        const uint8_t *s = bgra + size_t(y) * size_t(stride);
        uint8_t *d = rgba.data() + size_t(y) * size_t(width) * 4;
        for (int x = 0; x < width; x++, s += 4, d += 4) {
            int a = s[3];
            if (a == 0) {
                d[0] = d[1] = d[2] = d[3] = 0;
                continue;
            }
            d[0] = uint8_t(std::min(255, s[2] * 255 / a));
            d[1] = uint8_t(std::min(255, s[1] * 255 / a));
            d[2] = uint8_t(std::min(255, s[0] * 255 / a));
            d[3] = uint8_t(a);
        }
    }
    return encodeWith(AV_PIX_FMT_RGBA, width, height, rgba.data(), width * 4);
}

bool writeFile(const std::string &path, const std::vector<uint8_t> &data, std::string *error) {
    std::ofstream f(u8path(path), std::ios::binary | std::ios::trunc);
    if (f) f.write(reinterpret_cast<const char *>(data.data()), std::streamsize(data.size()));
    if (!f) {
        if (error) *error = "Cannot write " + path;
        return false;
    }
    return true;
}

void scaleFrameToBGRA(const VDImage &img, uint8_t *dst, int dw, int dh, int dstride, double rx, double ry, double rw,
                      double rh, bool nearest, float brightness) {
    if (rw <= 0 || rh <= 0 || img.width <= 0 || img.height <= 0) return;
    // Visible part of the destination rectangle.
    int x0 = std::max(0, int(std::floor(rx))), y0 = std::max(0, int(std::floor(ry)));
    int x1 = std::min(dw, int(std::ceil(rx + rw))), y1 = std::min(dh, int(std::ceil(ry + rh)));
    if (x1 <= x0 || y1 <= y0) return;
    // Source rows / columns that map onto it (whole picture when it fits, a crop when zoomed in).
    double sx = img.width / rw, sy = img.height / rh;
    int cs = img.format == VD_IMG_BIPLANAR ? std::max(1 << img.shift_x, 1 << img.shift_y) : 1;
    int srcX0 = std::clamp(int(std::floor((x0 - rx) * sx)) / cs * cs, 0, img.width - 1);
    int srcY0 = std::clamp(int(std::floor((y0 - ry) * sy)) / cs * cs, 0, img.height - 1);
    int srcX1 = std::clamp(int(std::ceil((x1 - rx) * sx)), srcX0 + 1, img.width);
    int srcY1 = std::clamp(int(std::ceil((y1 - ry) * sy)), srcY0 + 1, img.height);
    int sw = srcX1 - srcX0, sh = srcY1 - srcY0;
    // Destination rectangle of that crop.
    double cx0 = rx + srcX0 / sx, cy0 = ry + srcY0 / sy;
    int outW = std::max(1, int(std::lround(sw / sx))), outH = std::max(1, int(std::lround(sh / sy)));
    int ox = int(std::lround(cx0)), oy = int(std::lround(cy0));

    AVPixelFormat src = sourceFormat(img);
    SwsContext *sws = sws_getContext(sw, sh, src, outW, outH, AV_PIX_FMT_BGRA, nearest ? SWS_POINT : SWS_BILINEAR,
                                     nullptr, nullptr, nullptr);
    if (!sws) return;
    setColorspace(sws, img);
    int bpp0 = img.format == VD_IMG_BGRA ? 4 : (img.bits > 8 ? 2 : 1);
    const uint8_t *sd[4] = {img.data[0] + size_t(srcY0) * size_t(img.linesize[0]) + size_t(srcX0) * size_t(bpp0), nullptr,
                            nullptr, nullptr};
    int sl[4] = {img.linesize[0], img.linesize[1], 0, 0};
    if (img.format == VD_IMG_BIPLANAR) {
        int cbpp = img.bits > 8 ? 4 : 2; // interleaved Cb Cr
        sd[1] = img.data[1] + size_t(srcY0 >> img.shift_y) * size_t(img.linesize[1]) +
                size_t(srcX0 >> img.shift_x) * size_t(cbpp);
    }
    std::vector<uint8_t> tmp(size_t(outW) * size_t(outH) * 4);
    uint8_t *dd[4] = {tmp.data(), nullptr, nullptr, nullptr};
    int dl[4] = {outW * 4, 0, 0, 0};
    sws_scale(sws, sd, sl, 0, sh, dd, dl);
    sws_freeContext(sws);
    int b = int(std::lround(std::clamp(brightness, 0.0f, 1.0f) * 256));
    for (int y = 0; y < outH; y++) {
        int ty = oy + y;
        if (ty < 0 || ty >= dh) continue;
        const uint8_t *s = tmp.data() + size_t(y) * size_t(outW) * 4;
        uint8_t *d = dst + size_t(ty) * size_t(dstride);
        for (int x = 0; x < outW; x++) {
            int tx = ox + x;
            if (tx < 0 || tx >= dw) continue;
            const uint8_t *p = s + size_t(x) * 4;
            uint8_t *q = d + size_t(tx) * 4;
            if (b >= 256) {
                q[0] = p[0];
                q[1] = p[1];
                q[2] = p[2];
            } else {
                q[0] = uint8_t((p[0] * b) >> 8);
                q[1] = uint8_t((p[1] * b) >> 8);
                q[2] = uint8_t((p[2] * b) >> 8);
            }
            q[3] = 255;
        }
    }
}

} // namespace tp
