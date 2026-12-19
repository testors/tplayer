#include "vdecoder.h"
#include "vd_internal.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/hwcontext.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>

#if defined(__APPLE__)
#include <CoreMedia/CoreMedia.h>
#include <VideoToolbox/VideoToolbox.h>
#endif
#include <stdlib.h>
#include <string.h>

struct VDDecoder {
    char *path;
    AVFormatContext *fmt;
    AVStream *st;
    int si;

    AVCodecContext *ctx;

    AVPacket *pkt;
    int pkt_pending;     // d->pkt holds a packet the decoder has not accepted yet
    AVFrame *frame;
    int input_eof;       // flush (NULL) packet sent
    int error_streak;

    // Keyframe alignment after a seek: drop packets until the wanted keyframe packet shows up.
    int aligning;
    int64_t want_pts, want_dts;
    int seek_retries;
    int no_overshoot;

    // Software frame -> VDImage conversion.
    struct SwsContext *sws;

    // Optional hardware decoding (tplayer-verify --hw): VideoToolbox, D3D11VA or VA-API.
    AVBufferRef *hw_device;
    enum AVPixelFormat hw_pix_fmt;
    int hw_requested;
    int hw_active;
    AVFrame *sw_frame;
};

// ---------------------------------------------------------------------------------------------
// Helpers

void vd_error_string(int err, char *buf, int buflen) {
    if (av_strerror(err, buf, (size_t)buflen) < 0) snprintf(buf, (size_t)buflen, "error %d", err);
}

void vd_free(void *p) { free(p); }

static void set_err(char *err, int errlen, const char *what, int code) {
    char e[128];
    vd_error_string(code, e, sizeof e);
    snprintf(err, (size_t)errlen, "%s: %s", what, e);
}

static int pick_video_stream(AVFormatContext *fmt) {
    int best = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
    if (best >= 0 && !(fmt->streams[best]->disposition & AV_DISPOSITION_ATTACHED_PIC)) return best;
    // Fall back to the largest video stream that is not cover art.
    int64_t best_area = -1;
    best = -1;
    for (unsigned i = 0; i < fmt->nb_streams; i++) {
        AVStream *st = fmt->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO) continue;
        if (st->disposition & AV_DISPOSITION_ATTACHED_PIC) continue;
        int64_t area = (int64_t)st->codecpar->width * st->codecpar->height;
        if (area > best_area) { best_area = area; best = (int)i; }
    }
    return best;
}


static enum AVHWDeviceType platform_hw_type(void) {
#if defined(__APPLE__)
    return AV_HWDEVICE_TYPE_VIDEOTOOLBOX;
#elif defined(_WIN32)
    return AV_HWDEVICE_TYPE_D3D11VA;
#else
    return AV_HWDEVICE_TYPE_VAAPI;
#endif
}

// Pixel format of the platform's hwaccel for this decoder (AV_PIX_FMT_NONE: not supported).
static enum AVPixelFormat hw_format_for(const AVCodec *codec) {
    enum AVHWDeviceType type = platform_hw_type();
    for (int i = 0;; i++) {
        const AVCodecHWConfig *c = avcodec_get_hw_config(codec, i);
        if (!c) return AV_PIX_FMT_NONE;
        if ((c->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX) && c->device_type == type) return c->pix_fmt;
    }
}

#if defined(__APPLE__)
// VideoToolbox's VP9 and AV1 decoders are supplemental: they must be registered before use. 0 when
// the Mac has no hardware decoder for the codec.
static int vt_supplemental_ready(enum AVCodecID id) {
    if (id != AV_CODEC_ID_VP9 && id != AV_CODEC_ID_AV1) return 1;
    CMVideoCodecType t = id == AV_CODEC_ID_VP9 ? kCMVideoCodecType_VP9 : kCMVideoCodecType_AV1;
    if (__builtin_available(macOS 11.0, *)) VTRegisterSupplementalVideoDecoderIfAvailable(t);
    return VTIsHardwareDecodeSupported(t) ? 1 : 0;
}
#endif

// The decoder for a codec: FFmpeg's native AV1 decoder only works with a hwaccel, dav1d is the
// software one.
static const AVCodec *find_decoder(enum AVCodecID id, int use_hw) {
    const AVCodec *codec = NULL;
    if (id == AV_CODEC_ID_AV1) codec = avcodec_find_decoder_by_name(use_hw ? "av1" : "libdav1d");
    if (!codec) codec = avcodec_find_decoder(id);
    return codec;
}

static enum AVPixelFormat get_format_cb(AVCodecContext *s, const enum AVPixelFormat *fmts) {
    VDDecoder *d = s->opaque;
    for (const enum AVPixelFormat *p = fmts; *p != AV_PIX_FMT_NONE; p++)
        if (*p == d->hw_pix_fmt) return *p;
    return avcodec_default_get_format(s, fmts);
}

static int open_codec(VDDecoder *d, int use_hw) {
    avcodec_free_context(&d->ctx);
    av_buffer_unref(&d->hw_device);

    enum AVCodecID id = d->st->codecpar->codec_id;
    const AVCodec *codec = NULL;
    d->hw_pix_fmt = AV_PIX_FMT_NONE;
    if (use_hw) {
        // Hardware only with the platform's hwaccel for this decoder and a working device; otherwise
        // the same software decoder as without hardware (dav1d for AV1).
        codec = find_decoder(id, 1);
        if (codec) d->hw_pix_fmt = hw_format_for(codec);
#if defined(__APPLE__)
        if (!vt_supplemental_ready(id)) d->hw_pix_fmt = AV_PIX_FMT_NONE;
#endif
        if (d->hw_pix_fmt == AV_PIX_FMT_NONE ||
            av_hwdevice_ctx_create(&d->hw_device, platform_hw_type(), NULL, NULL, 0) < 0) {
            av_buffer_unref(&d->hw_device);
            d->hw_pix_fmt = AV_PIX_FMT_NONE;
            use_hw = 0;
        }
    }
    if (!use_hw) codec = find_decoder(id, 0);
    if (!codec) return AVERROR_DECODER_NOT_FOUND;

    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return AVERROR(ENOMEM);
    int r = avcodec_parameters_to_context(ctx, d->st->codecpar);
    if (r < 0) { avcodec_free_context(&ctx); return r; }
    ctx->pkt_timebase = d->st->time_base;
    if (use_hw) {
        ctx->hw_device_ctx = av_buffer_ref(d->hw_device);
        ctx->opaque = d;
        ctx->get_format = get_format_cb;
        ctx->thread_count = 1;
    } else {
        ctx->thread_count = 0; // auto
        // Intra-only codecs (ProRes, DNxHD, MJPEG, ...): slice threads decode one frame with all cores
        // and add no output delay; frame threads would delay every seek by thread_count frames.
        const AVCodecDescriptor *cd = avcodec_descriptor_get(id);
        int intra = cd && (cd->props & AV_CODEC_PROP_INTRA_ONLY);
        ctx->thread_type = intra ? FF_THREAD_SLICE : (FF_THREAD_FRAME | FF_THREAD_SLICE);
    }
    // Carry each packet's file position through the decoder so frames map to packets exactly,
    // even when timestamps are duplicated or missing.
    ctx->flags |= AV_CODEC_FLAG_COPY_OPAQUE;
    r = avcodec_open2(ctx, codec, NULL);
    if (r < 0) { avcodec_free_context(&ctx); return r; }
    d->ctx = ctx;
    d->hw_active = use_hw;
    d->pkt_pending = 0;
    d->input_eof = 0;
    av_packet_unref(d->pkt);
    return 0;
}

static int seek_ts(VDDecoder *d, int64_t ts) {
    int r = av_seek_frame(d->fmt, d->si, ts, AVSEEK_FLAG_BACKWARD);
    if (r < 0) r = avformat_seek_file(d->fmt, d->si, INT64_MIN, ts, ts, 0);
    if (r < 0) r = avformat_seek_file(d->fmt, d->si, INT64_MIN, ts, INT64_MAX, 0);
    return r;
}

static int seek_to_start(VDDecoder *d) {
    int64_t start = d->st->start_time != AV_NOPTS_VALUE ? d->st->start_time : 0;
    int r = av_seek_frame(d->fmt, d->si, start, AVSEEK_FLAG_BACKWARD);
    if (r < 0) r = avformat_seek_file(d->fmt, d->si, INT64_MIN, start, INT64_MAX, 0);
    if (r < 0) r = avformat_seek_file(d->fmt, -1, INT64_MIN, 0, INT64_MAX, 0);
    return r;
}

// Called when the demuxer landed after the wanted keyframe (or hit EOF without finding it):
// seek further back. Returns 1 if a new attempt was started, 0 if we gave up.
static int retry_alignment(VDDecoder *d) {
    d->seek_retries++;
    if (d->seek_retries > 6) return 0;
    if (d->seek_retries == 6) {
        // Last resort: read from the very beginning and just wait for the packet.
        d->no_overshoot = 1;
        seek_to_start(d);
        return 1;
    }
    int64_t base = d->want_pts;
    if (base == AV_NOPTS_VALUE || (d->want_dts != AV_NOPTS_VALUE && d->want_dts < base)) base = d->want_dts;
    int64_t back = av_rescale_q((int64_t)1 << (d->seek_retries - 1), (AVRational){1, 1}, d->st->time_base);
    if (seek_ts(d, base - back) < 0) {
        d->no_overshoot = 1;
        d->seek_retries = 6;
        seek_to_start(d);
    }
    return 1;
}

static int packet_matches(VDDecoder *d, const AVPacket *p) {
    if (d->want_pts == AV_NOPTS_VALUE) return p->dts == d->want_dts;
    if (p->pts != AV_NOPTS_VALUE) return p->pts == d->want_pts;
    // A packet without pts (AVI, ...): the index keys such a keyframe by its dts, so compare that.
    return d->want_dts != AV_NOPTS_VALUE && p->dts == d->want_dts;
}

static int packet_after_target(VDDecoder *d, const AVPacket *p) {
    if (d->no_overshoot) return 0;
    // Every packet that precedes a keyframe in decode order is presented before it, so a packet
    // with a later pts means the demuxer positioned us past the keyframe. Without a pts, a later
    // dts (decode order) says the same.
    if (d->want_pts != AV_NOPTS_VALUE && p->pts != AV_NOPTS_VALUE) return p->pts > d->want_pts;
    return d->want_dts != AV_NOPTS_VALUE && p->dts != AV_NOPTS_VALUE && p->dts > d->want_dts;
}

// Reads the next packet of our stream into d->pkt. Returns 0, AVERROR_EOF or an error.
static int read_video_packet(VDDecoder *d) {
    for (;;) {
        int r = av_read_frame(d->fmt, d->pkt);
        if (r == AVERROR(EAGAIN)) continue;
        if (r < 0) {
            if (d->aligning) {
                if (retry_alignment(d)) continue;
                d->aligning = 0;
            }
            return r;
        }
        if (d->pkt->stream_index != d->si) { av_packet_unref(d->pkt); continue; }
        if (d->aligning) {
            if (packet_matches(d, d->pkt)) { d->aligning = 0; return 0; }
            int late = packet_after_target(d, d->pkt);
            av_packet_unref(d->pkt);
            if (late && !retry_alignment(d)) { d->aligning = 0; return AVERROR_EOF; }
            continue;
        }
        return 0;
    }
}

// ---------------------------------------------------------------------------------------------
// Open / close

VDDecoder *vd_open(const char *path, char *err, int errlen) { return vd_open_ex(path, 0, err, errlen); }

VDDecoder *vd_open_ex(const char *path, int allow_hw, char *err, int errlen) {
    err[0] = 0;
    VDDecoder *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    d->path = strdup(path);
    d->pkt = av_packet_alloc();
    d->frame = av_frame_alloc();
    d->sw_frame = av_frame_alloc();
    d->want_pts = d->want_dts = AV_NOPTS_VALUE;
    d->hw_pix_fmt = AV_PIX_FMT_NONE;

    int r = avformat_open_input(&d->fmt, path, NULL, NULL);
    if (r < 0) { set_err(err, errlen, "open", r); vd_close(d); return NULL; }
    r = avformat_find_stream_info(d->fmt, NULL);
    if (r < 0) { set_err(err, errlen, "stream info", r); vd_close(d); return NULL; }

    d->si = pick_video_stream(d->fmt);
    if (d->si < 0) { snprintf(err, (size_t)errlen, "no video stream"); vd_close(d); return NULL; }
    d->st = d->fmt->streams[d->si];
    for (unsigned i = 0; i < d->fmt->nb_streams; i++)
        d->fmt->streams[i]->discard = ((int)i == d->si) ? AVDISCARD_DEFAULT : AVDISCARD_ALL;

    d->hw_requested = allow_hw ? 1 : 0;
    r = open_codec(d, d->hw_requested);
    if (r < 0 && d->hw_requested) r = open_codec(d, 0);
    if (r < 0) { set_err(err, errlen, "decoder", r); vd_close(d); return NULL; }
    if (d->hw_active) {
        // Probe: the hardware may still refuse a specific profile (4:4:4, 10-bit H.264, ...); then
        // libavcodec silently falls back to single-threaded software. Reopen with threads instead.
        VDFrameInfo fi;
        VDImage *img = NULL;
        int pr = vd_decode_next(d, &fi, &img);
        vd_image_free(img);
        if (pr < 0 || (pr == 1 && !fi.hw)) {
            r = open_codec(d, 0);
            if (r < 0) { set_err(err, errlen, "decoder", r); vd_close(d); return NULL; }
        }
        avcodec_flush_buffers(d->ctx);
        av_packet_unref(d->pkt);
        d->pkt_pending = 0;
        d->input_eof = 0;
        seek_to_start(d);
    }
    return d;
}

void vd_close(VDDecoder *d) {
    if (!d) return;
    avcodec_free_context(&d->ctx);
    av_buffer_unref(&d->hw_device);
    avformat_close_input(&d->fmt);
    av_packet_free(&d->pkt);
    av_frame_free(&d->frame);
    av_frame_free(&d->sw_frame);
    sws_freeContext(d->sws);
    free(d->path);
    free(d);
}

static void copy_str(char *dst, size_t n, const char *src) {
    snprintf(dst, n, "%s", src ? src : "");
}

void vd_get_info(VDDecoder *d, VDStreamInfo *info) {
    memset(info, 0, sizeof *info);
    AVStream *st = d->st;
    AVCodecParameters *par = st->codecpar;
    info->stream_index = d->si;
    info->width = par->width;
    info->height = par->height;
    info->sar_num = par->sample_aspect_ratio.num;
    info->sar_den = par->sample_aspect_ratio.den;
    info->tb_num = st->time_base.num;
    info->tb_den = st->time_base.den;
    AVRational fr = st->avg_frame_rate;
    if (fr.num <= 0 || fr.den <= 0) fr = st->r_frame_rate;
    info->fr_num = fr.num > 0 && fr.den > 0 ? fr.num : 0;
    info->fr_den = fr.num > 0 && fr.den > 0 ? fr.den : 0;
    info->start_time = st->start_time;
    info->duration = st->duration;
    info->nb_frames = st->nb_frames;
    info->bit_rate = par->bit_rate > 0 ? par->bit_rate : d->fmt->bit_rate;
    info->file_size = d->fmt->pb ? avio_size(d->fmt->pb) : 0;
    const AVCodecDescriptor *cd = avcodec_descriptor_get(par->codec_id);
    copy_str(info->codec_name, sizeof info->codec_name, cd ? cd->name : "?");
    copy_str(info->codec_long_name, sizeof info->codec_long_name, cd ? cd->long_name : "?");
    copy_str(info->format_name, sizeof info->format_name, d->fmt->iformat->name);
    copy_str(info->pix_fmt, sizeof info->pix_fmt, av_get_pix_fmt_name((enum AVPixelFormat)par->format));
    snprintf(info->color_desc, sizeof info->color_desc, "%s/%s/%s %s",
             par->color_space != AVCOL_SPC_UNSPECIFIED ? av_color_space_name(par->color_space) : "-",
             par->color_primaries != AVCOL_PRI_UNSPECIFIED ? av_color_primaries_name(par->color_primaries) : "-",
             par->color_trc != AVCOL_TRC_UNSPECIFIED ? av_color_transfer_name(par->color_trc) : "-",
             par->color_range == AVCOL_RANGE_JPEG ? "full" : "tv");
    info->format_start_us = d->fmt->start_time;
    info->format_duration_us = d->fmt->duration;
    info->hw_requested = d->hw_requested;
}

void vd_decoder_description(VDDecoder *d, char *buf, int buflen) {
    const char *name = d->ctx && d->ctx->codec ? d->ctx->codec->name : "?";
    if (d->hw_active)
        snprintf(buf, (size_t)buflen, "%s (%s)", name, av_hwdevice_get_type_name(platform_hw_type()));
    else if (d->ctx && d->ctx->thread_count > 0)
        snprintf(buf, (size_t)buflen, "%s (software, %d threads)", name, d->ctx->thread_count);
    else
        snprintf(buf, (size_t)buflen, "%s (software, automatic threads)", name);
}

// ---------------------------------------------------------------------------------------------
// Packet scan

int vd_scan_packets(const char *path, int stream_index, VDPacketInfo **out, int64_t *count,
                    VDProgressCallback cb, void *cb_ctx) {
    return vd_scan_packets_ex(path, stream_index, out, count, NULL, cb, cb_ctx);
}

int vd_scan_packets_ex(const char *path, int stream_index, VDPacketInfo **out, int64_t *count,
                       VDSubSource **subs_out, VDProgressCallback cb, void *cb_ctx) {
    *out = NULL;
    *count = 0;
    if (subs_out) *subs_out = NULL;
    AVFormatContext *fmt = NULL;
    int r = avformat_open_input(&fmt, path, NULL, NULL);
    if (r < 0) return r;
    r = avformat_find_stream_info(fmt, NULL);
    if (r < 0 || stream_index < 0 || stream_index >= (int)fmt->nb_streams) {
        avformat_close_input(&fmt);
        return r < 0 ? r : AVERROR_STREAM_NOT_FOUND;
    }
    for (unsigned i = 0; i < fmt->nb_streams; i++)
        fmt->streams[i]->discard = ((int)i == stream_index) ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    // Subtitle packets are tiny: collect them in the same pass (re-enables their streams).
    VDSubSource *subs = subs_out ? vd_sub_source_begin(fmt) : NULL;

    int64_t total = fmt->pb ? avio_size(fmt->pb) : 0;
    int64_t cap = 8192, n = 0;
    VDPacketInfo *arr = malloc(sizeof(VDPacketInfo) * (size_t)cap);
    AVPacket *pkt = av_packet_alloc();
    if (!arr || !pkt) {
        free(arr); av_packet_free(&pkt); vd_sub_source_free(subs); avformat_close_input(&fmt);
        return AVERROR(ENOMEM);
    }

    int64_t iter = 0;
    for (;;) {
        r = av_read_frame(fmt, pkt);
        if (r == AVERROR(EAGAIN)) continue;
        if (r < 0) break;
        if (pkt->stream_index == stream_index) {
            if (n == cap) {
                cap *= 2;
                VDPacketInfo *na = realloc(arr, sizeof(VDPacketInfo) * (size_t)cap);
                if (!na) { r = AVERROR(ENOMEM); av_packet_unref(pkt); break; }
                arr = na;
            }
            VDPacketInfo *e = &arr[n++];
            e->pts = pkt->pts;
            e->dts = pkt->dts;
            e->pos = pkt->pos;
            e->size = pkt->size;
            e->flags = pkt->flags & (AV_PKT_FLAG_KEY | AV_PKT_FLAG_DISCARD);
        } else if (subs) {
            vd_sub_source_add_packet(subs, pkt);
        }
        av_packet_unref(pkt);
        if (cb && (++iter & 511) == 0) {
            double frac = total > 0 && fmt->pb ? (double)avio_tell(fmt->pb) / (double)total : 0;
            if (cb(cb_ctx, frac, arr, n)) { r = AVERROR_EXIT; break; }
        }
    }
    av_packet_free(&pkt);
    avformat_close_input(&fmt);
    if (r == AVERROR_EOF) r = 0;
    if (r < 0 && r != AVERROR_EXIT && n > 0) r = 0; // truncated / damaged tail: keep what we have
    if (r < 0) { free(arr); vd_sub_source_free(subs); return r; }
    if (cb) cb(cb_ctx, 1.0, arr, n);
    *out = arr;
    *count = n;
    if (subs_out) *subs_out = vd_sub_source_finish(subs);
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Seeking and decoding

int vd_seek_keyframe(VDDecoder *d, int64_t key_pts, int64_t key_dts) {
    avcodec_flush_buffers(d->ctx);
    av_packet_unref(d->pkt);
    d->pkt_pending = 0;
    d->input_eof = 0;
    d->error_streak = 0;
    d->want_pts = key_pts;
    d->want_dts = key_dts;
    d->aligning = 1;
    d->seek_retries = 0;
    d->no_overshoot = 0;
    // Seek by pts first: it lands exactly on the keyframe for pts-indexed containers (Matroska) and,
    // since dts <= pts, also for dts-indexed ones (MP4/MOV). Late landings are corrected by retries.
    int64_t ts = key_pts != AV_NOPTS_VALUE ? key_pts : key_dts;
    if (ts == AV_NOPTS_VALUE || seek_ts(d, ts) < 0) {
        d->no_overshoot = 1;
        d->seek_retries = 6;
        return seek_to_start(d) < 0 ? AVERROR(EIO) : 0;
    }
    return 0;
}

void vd_image_free(VDImage *img) {
    if (!img) return;
    AVFrame *f = img->priv;
    av_frame_free(&f);
    free(img);
}

// Software-decoded frame -> VDImage. YUV stays YUV (bi-planar, same chroma subsampling, 8 or 10 bit)
// so nothing is lost; other formats become BGRA. A plain repack for YUV (no matrix or range conversion).
static int sw_frame_to_image(VDDecoder *d, AVFrame *f, VDImage **out) {
    enum AVPixelFormat src = (enum AVPixelFormat)f->format;
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(src);
    if (!desc) return AVERROR(EINVAL);
    int full = f->color_range == AVCOL_RANGE_JPEG || src == AV_PIX_FMT_YUVJ420P || src == AV_PIX_FMT_YUVJ422P ||
               src == AV_PIX_FMT_YUVJ444P;
    int hi = desc->comp[0].depth > 8;
    int yuv = !(desc->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) && desc->nb_components >= 3;
    int sx = desc->log2_chroma_w, sy = desc->log2_chroma_h;
    enum AVPixelFormat dst = AV_PIX_FMT_BGRA;
    if (yuv) {
        if (sx == 1 && sy == 1) dst = hi ? AV_PIX_FMT_P010LE : AV_PIX_FMT_NV12;
        else if (sx == 1 && sy == 0) dst = hi ? AV_PIX_FMT_P210LE : AV_PIX_FMT_NV16;
        else if (sx == 0 && sy == 0) dst = hi ? AV_PIX_FMT_P410LE : AV_PIX_FMT_NV24;
        else yuv = 0; // 4:1:1, 4:1:0 -> RGB
    }
    AVFrame *o = av_frame_alloc();
    if (!o) return AVERROR(ENOMEM);
    o->format = dst;
    o->width = f->width;
    o->height = f->height;
    int r = av_frame_get_buffer(o, 64);
    if (r < 0) { av_frame_free(&o); return r; }

    d->sws = sws_getCachedContext(d->sws, f->width, f->height, src, f->width, f->height, dst,
                                  SWS_BILINEAR | SWS_ACCURATE_RND, NULL, NULL, NULL);
    if (!d->sws) { av_frame_free(&o); return AVERROR(EINVAL); }
    if (!yuv && !(desc->flags & AV_PIX_FMT_FLAG_RGB)) {
        int cs = f->colorspace;
        if (cs == AVCOL_SPC_UNSPECIFIED || cs == AVCOL_SPC_RGB) cs = (f->height >= 720) ? SWS_CS_ITU709 : SWS_CS_ITU601;
        sws_setColorspaceDetails(d->sws, sws_getCoefficients(cs), full, sws_getCoefficients(SWS_CS_DEFAULT), 1,
                                 0, 1 << 16, 1 << 16);
    }
    sws_scale(d->sws, (const uint8_t *const *)f->data, f->linesize, 0, f->height, o->data, o->linesize);

    VDImage *img = calloc(1, sizeof *img);
    if (!img) { av_frame_free(&o); return AVERROR(ENOMEM); }
    img->format = yuv ? VD_IMG_BIPLANAR : VD_IMG_BGRA;
    img->width = f->width;
    img->height = f->height;
    img->bits = yuv && hi ? 10 : 8;
    img->shift_x = yuv ? sx : 0;
    img->shift_y = yuv ? sy : 0;
    img->full_range = full;
    // Untagged video: BT.709 for HD, BT.601 for SD (common player behaviour).
    int hd = f->height >= 720 || f->width >= 1280;
    int m = f->colorspace;
    img->matrix = (m == AVCOL_SPC_UNSPECIFIED || m == AVCOL_SPC_RGB || m == AVCOL_SPC_RESERVED)
                      ? (hd ? AVCOL_SPC_BT709 : AVCOL_SPC_SMPTE170M) : m;
    img->data[0] = o->data[0];
    img->data[1] = yuv ? o->data[1] : NULL;
    img->linesize[0] = o->linesize[0];
    img->linesize[1] = yuv ? o->linesize[1] : 0;
    int64_t total = 0;
    for (int i = 0; i < AV_NUM_DATA_POINTERS && o->buf[i]; i++) total += (int64_t)o->buf[i]->size;
    img->bytes = total;
    img->priv = o;
    *out = img;
    return 0;
}

static int deliver_frame(VDDecoder *d, AVFrame *f, VDFrameInfo *info, VDImage **out) {
    memset(info, 0, sizeof *info);
    info->pts = f->pts != AV_NOPTS_VALUE ? f->pts : f->best_effort_timestamp;
    info->pos = (int64_t)(intptr_t)f->opaque - 1;
    info->duration = f->duration;
    info->pict_type = av_get_picture_type_char(f->pict_type);
    info->key = (f->flags & AV_FRAME_FLAG_KEY) ? 1 : 0;
    info->interlaced = (f->flags & AV_FRAME_FLAG_INTERLACED) ? 1 : 0;
    info->corrupt = (f->flags & AV_FRAME_FLAG_CORRUPT) ? 1 : 0;
    info->width = f->width;
    info->height = f->height;
    if (d->hw_active && f->format == d->hw_pix_fmt) {
        // Download the surface (NV12 / P010) and repack it like a software frame.
        av_frame_unref(d->sw_frame);
        int r = av_hwframe_transfer_data(d->sw_frame, f, 0);
        if (r < 0) return r;
        av_frame_copy_props(d->sw_frame, f);
        info->hw = 1;
        r = sw_frame_to_image(d, d->sw_frame, out);
        av_frame_unref(d->sw_frame);
        return r;
    }
    return sw_frame_to_image(d, f, out);
}

int vd_decode_next(VDDecoder *d, VDFrameInfo *info, VDImage **out) {
    *out = NULL;
    for (;;) {
        int r = avcodec_receive_frame(d->ctx, d->frame);
        if (r == 0) {
            d->error_streak = 0;
            r = deliver_frame(d, d->frame, info, out);
            av_frame_unref(d->frame);
            return r < 0 ? r : 1;
        }
        if (r == AVERROR_EOF) return 0;
        if (r != AVERROR(EAGAIN)) {
            // A damaged packet: keep going unless the decoder is persistently failing.
            if (++d->error_streak > 64) return r;
            continue;
        }
        if (d->input_eof) return 0;
        if (!d->pkt_pending) {
            r = read_video_packet(d);
            if (r < 0) {
                avcodec_send_packet(d->ctx, NULL); // drain (also on read errors)
                d->input_eof = 1;
                continue;
            }
            d->pkt->opaque = (void *)(intptr_t)(d->pkt->pos + 1);
            d->pkt_pending = 1;
        }
        r = avcodec_send_packet(d->ctx, d->pkt);
        if (r == AVERROR(EAGAIN)) continue; // receive first, then resend the same packet
        av_packet_unref(d->pkt);
        d->pkt_pending = 0;
        if (r < 0 && r != AVERROR_INVALIDDATA) {
            if (++d->error_streak > 64) return r;
        }
    }
}
