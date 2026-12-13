// Audio decoding for playback: one audio stream, decoded and converted to planar float stereo at the
// stream's sample rate, with sample-accurate seeking.

#include "vdecoder.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct VDAudio {
    char *path;
    AVFormatContext *fmt;
    AVStream *st;
    int si;
    AVCodecContext *ctx;
    SwrContext *swr;
    AVChannelLayout in_layout;
    int in_rate, in_fmt;
    int out_rate;
    AVPacket *pkt;
    AVFrame *frame;
    int eof;            // demuxer exhausted and decoder drained

    // Converted samples not handed out yet.
    float *buf[2];
    int len, cap;       // frames in buf / capacity
    double buf_pts;     // time of buf[.][0] in seconds (NAN if unknown)
    double skip_until;  // after a seek: drop samples before this time (NAN = none)
};

static void fill_info(const AVStream *st, VDAudioInfo *in) {
    memset(in, 0, sizeof *in);
    const AVCodecParameters *p = st->codecpar;
    in->stream_index = st->index;
    in->sample_rate = p->sample_rate;
    in->channels = p->ch_layout.nb_channels;
    in->is_default = (st->disposition & AV_DISPOSITION_DEFAULT) ? 1 : 0;
    const AVCodecDescriptor *cd = avcodec_descriptor_get(p->codec_id);
    snprintf(in->codec, sizeof in->codec, "%s", cd ? cd->name : "?");
    const AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
    const AVDictionaryEntry *title = av_dict_get(st->metadata, "title", NULL, 0);
    snprintf(in->language, sizeof in->language, "%s", lang ? lang->value : "");
    snprintf(in->title, sizeof in->title, "%s", title ? title->value : "");
    if (av_channel_layout_describe(&p->ch_layout, in->layout, sizeof in->layout) < 0) in->layout[0] = 0;
}

int vd_audio_streams(const char *path, VDAudioInfo *out, int max, int *best) {
    AVFormatContext *fmt = NULL;
    *best = -1;
    if (avformat_open_input(&fmt, path, NULL, NULL) < 0) return 0;
    avformat_find_stream_info(fmt, NULL);
    int n = 0;
    int b = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    for (unsigned i = 0; i < fmt->nb_streams && n < max; i++) {
        AVStream *st = fmt->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO || !avcodec_find_decoder(st->codecpar->codec_id)) continue;
        if ((int)i == b) *best = n;
        fill_info(st, &out[n++]);
    }
    avformat_close_input(&fmt);
    return n;
}

static void set_err(char *err, int errlen, const char *what, int code) {
    char e[128] = "";
    if (code) vd_error_string(code, e, sizeof e);
    snprintf(err, (size_t)errlen, code ? "%s: %s" : "%s", what, e);
}

VDAudio *vd_audio_open(const char *path, int stream_index, char *err, int errlen) {
    VDAudio *a = calloc(1, sizeof *a);
    if (!a) { set_err(err, errlen, "out of memory", 0); return NULL; }
    a->buf_pts = NAN;
    a->skip_until = NAN;
    a->path = strdup(path);
    int r = a->path ? avformat_open_input(&a->fmt, path, NULL, NULL) : AVERROR(ENOMEM);
    if (r < 0) { set_err(err, errlen, "cannot open file", r); vd_audio_close(a); return NULL; }
    avformat_find_stream_info(a->fmt, NULL);
    if (stream_index < 0) stream_index = av_find_best_stream(a->fmt, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (stream_index < 0 || stream_index >= (int)a->fmt->nb_streams ||
        a->fmt->streams[stream_index]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
        set_err(err, errlen, "no audio stream", 0);
        vd_audio_close(a);
        return NULL;
    }
    a->si = stream_index;
    a->st = a->fmt->streams[stream_index];
    for (unsigned i = 0; i < a->fmt->nb_streams; i++)
        a->fmt->streams[i]->discard = (int)i == stream_index ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    const AVCodec *codec = avcodec_find_decoder(a->st->codecpar->codec_id);
    a->ctx = codec ? avcodec_alloc_context3(codec) : NULL;
    if (!a->ctx) { set_err(err, errlen, "no decoder for this audio format", 0); vd_audio_close(a); return NULL; }
    avcodec_parameters_to_context(a->ctx, a->st->codecpar);
    a->ctx->pkt_timebase = a->st->time_base;
    r = avcodec_open2(a->ctx, codec, NULL);
    if (r < 0) { set_err(err, errlen, "cannot open audio decoder", r); vd_audio_close(a); return NULL; }
    a->out_rate = a->ctx->sample_rate > 0 ? a->ctx->sample_rate : 48000;
    a->pkt = av_packet_alloc();
    a->frame = av_frame_alloc();
    if (!a->pkt || !a->frame) { set_err(err, errlen, "out of memory", 0); vd_audio_close(a); return NULL; }
    return a;
}

void vd_audio_close(VDAudio *a) {
    if (!a) return;
    swr_free(&a->swr);
    av_channel_layout_uninit(&a->in_layout);
    avcodec_free_context(&a->ctx);
    avformat_close_input(&a->fmt);
    av_packet_free(&a->pkt);
    av_frame_free(&a->frame);
    free(a->path);
    free(a->buf[0]);
    free(a->buf[1]);
    free(a);
}

void vd_audio_info(VDAudio *a, VDAudioInfo *info) {
    fill_info(a->st, info);
    info->sample_rate = a->out_rate; // output rate
}

static int ensure_swr(VDAudio *a, const AVFrame *f) {
    if (a->swr && f->sample_rate == a->in_rate && f->format == a->in_fmt &&
        !av_channel_layout_compare(&f->ch_layout, &a->in_layout))
        return 0;
    swr_free(&a->swr);
    av_channel_layout_uninit(&a->in_layout);
    AVChannelLayout in = f->ch_layout;
    AVChannelLayout fallback;
    if (in.order == AV_CHANNEL_ORDER_UNSPEC) { av_channel_layout_default(&fallback, in.nb_channels); in = fallback; }
    AVChannelLayout out = AV_CHANNEL_LAYOUT_STEREO;
    int r = swr_alloc_set_opts2(&a->swr, &out, AV_SAMPLE_FMT_FLTP, a->out_rate, &in, f->format, f->sample_rate, 0, NULL);
    if (r >= 0) r = swr_init(a->swr);
    if (r < 0) { swr_free(&a->swr); return r; }
    av_channel_layout_copy(&a->in_layout, &f->ch_layout);
    a->in_rate = f->sample_rate;
    a->in_fmt = f->format;
    return 0;
}

static int reserve(VDAudio *a, int frames) {
    if (a->len + frames <= a->cap) return 0;
    int cap = a->cap ? a->cap : 8192;
    while (cap < a->len + frames) cap *= 2;
    for (int c = 0; c < 2; c++) {
        float *n = realloc(a->buf[c], sizeof(float) * (size_t)cap);
        if (!n) return AVERROR(ENOMEM);
        a->buf[c] = n;
    }
    a->cap = cap;
    return 0;
}

// Converts one decoded frame into the buffer (dropping what lies before skip_until).
static int append_frame(VDAudio *a, AVFrame *f) {
    int r = ensure_swr(a, f);
    if (r < 0) return r;
    int64_t ts = f->best_effort_timestamp != AV_NOPTS_VALUE ? f->best_effort_timestamp : f->pts;
    double t = ts != AV_NOPTS_VALUE ? ts * av_q2d(a->st->time_base) : NAN;
    int max_out = swr_get_out_samples(a->swr, f->nb_samples);
    if (max_out <= 0) return 0;
    if ((r = reserve(a, max_out)) < 0) return r;
    uint8_t *dst[2] = {(uint8_t *)(a->buf[0] + a->len), (uint8_t *)(a->buf[1] + a->len)};
    int n = swr_convert(a->swr, dst, max_out, (const uint8_t *const *)f->extended_data, f->nb_samples);
    if (n <= 0) return n;
    if (a->len == 0) a->buf_pts = t;
    a->len += n;
    if (!isnan(a->skip_until) && !isnan(a->buf_pts)) {
        // Sample-accurate start after a seek.
        int drop = (int)llround((a->skip_until - a->buf_pts) * a->out_rate);
        if (drop > 0) {
            if (drop >= a->len) {
                a->len = 0;
                a->buf_pts = NAN;
                return 0;
            }
            for (int c = 0; c < 2; c++) memmove(a->buf[c], a->buf[c] + drop, sizeof(float) * (size_t)(a->len - drop));
            a->len -= drop;
            a->buf_pts += (double)drop / a->out_rate;
        }
        a->skip_until = NAN;
    }
    return 0;
}

// Decodes until at least `want` frames are buffered or the stream ends.
static int fill(VDAudio *a, int want) {
    while (a->len < want && !a->eof) {
        int r = avcodec_receive_frame(a->ctx, a->frame);
        if (r == 0) {
            r = append_frame(a, a->frame);
            av_frame_unref(a->frame);
            if (r < 0) return r;
            continue;
        }
        if (r == AVERROR_EOF) { a->eof = 1; break; }
        if (r != AVERROR(EAGAIN)) return r;
        r = av_read_frame(a->fmt, a->pkt);
        if (r == AVERROR(EAGAIN)) continue;
        if (r < 0) {
            avcodec_send_packet(a->ctx, NULL); // end of file (or a damaged tail): drain the decoder
            continue;
        }
        if (a->pkt->stream_index == a->si) {
            r = avcodec_send_packet(a->ctx, a->pkt);
            if (r < 0 && r != AVERROR(EAGAIN) && r != AVERROR_INVALIDDATA) { av_packet_unref(a->pkt); return r; }
        }
        av_packet_unref(a->pkt);
    }
    return 0;
}

// Opens the file again: the exact equivalent of reading from the start (some demuxers cannot seek
// before their first index entry, and MP4 removes encoder priming only on the first read).
static int reopen(VDAudio *a) {
    AVFormatContext *fmt = NULL;
    int r = avformat_open_input(&fmt, a->path, NULL, NULL);
    if (r < 0) return r;
    avformat_find_stream_info(fmt, NULL);
    if (a->si >= (int)fmt->nb_streams || fmt->streams[a->si]->codecpar->codec_type != AVMEDIA_TYPE_AUDIO) {
        avformat_close_input(&fmt);
        return AVERROR_STREAM_NOT_FOUND;
    }
    for (unsigned i = 0; i < fmt->nb_streams; i++)
        fmt->streams[i]->discard = (int)i == a->si ? AVDISCARD_DEFAULT : AVDISCARD_ALL;
    // A fresh decoder too: a flushed one can keep state from before (e.g. AAC overlap).
    AVStream *st = fmt->streams[a->si];
    const AVCodec *codec = avcodec_find_decoder(st->codecpar->codec_id);
    AVCodecContext *ctx = codec ? avcodec_alloc_context3(codec) : NULL;
    if (!ctx) { avformat_close_input(&fmt); return AVERROR(ENOMEM); }
    avcodec_parameters_to_context(ctx, st->codecpar);
    ctx->pkt_timebase = st->time_base;
    if ((r = avcodec_open2(ctx, codec, NULL)) < 0) { avcodec_free_context(&ctx); avformat_close_input(&fmt); return r; }
    avcodec_free_context(&a->ctx);
    avformat_close_input(&a->fmt);
    a->ctx = ctx;
    a->fmt = fmt;
    a->st = st;
    return 0;
}

int vd_audio_seek(VDAudio *a, double seconds) {
    // Start decoding a little earlier and drop samples up to the target: codecs with overlapping
    // frames (AAC, Opus, MP3, ...) need the previous packets to decode the first ones correctly, and
    // MP4 encoder priming is only removed when decoding from the very first packet.
    const double preroll = 0.5;
    double tb = av_q2d(a->st->time_base);
    double start = a->st->start_time != AV_NOPTS_VALUE ? a->st->start_time * tb : 0;
    int r;
    if (seconds - preroll <= start) {
        r = reopen(a);
    } else {
        int64_t ts = (int64_t)floor((seconds - preroll) / tb);
        r = avformat_seek_file(a->fmt, a->si, INT64_MIN, ts, ts, AVSEEK_FLAG_BACKWARD);
        if (r < 0) r = av_seek_frame(a->fmt, a->si, ts, AVSEEK_FLAG_BACKWARD);
        if (r < 0) r = reopen(a); // last resort: decode forward from the start
    }
    avcodec_flush_buffers(a->ctx);
    if (a->swr) swr_init(a->swr); // drop resampler history
    a->len = 0;
    a->buf_pts = NAN;
    a->eof = 0;
    a->skip_until = seconds;
    return r < 0 ? r : 0;
}

int vd_audio_read(VDAudio *a, float *left, float *right, int max_frames, double *pts) {
    int r = fill(a, max_frames);
    if (r < 0 && a->len == 0) return r;
    int n = a->len < max_frames ? a->len : max_frames;
    if (n == 0) return 0;
    *pts = a->buf_pts;
    memcpy(left, a->buf[0], sizeof(float) * (size_t)n);
    memcpy(right, a->buf[1], sizeof(float) * (size_t)n);
    for (int c = 0; c < 2; c++) memmove(a->buf[c], a->buf[c] + n, sizeof(float) * (size_t)(a->len - n));
    a->len -= n;
    if (!isnan(a->buf_pts)) a->buf_pts += (double)n / a->out_rate;
    return n;
}
