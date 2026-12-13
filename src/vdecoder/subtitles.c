// Subtitle demuxing, decoding and rendering.
//
// Text subtitles (SRT, ASS/SSA, WebVTT, SAMI, mov_text, ...) are decoded by FFmpeg into ASS events and
// rendered by libass, like mpv / IINA do. Bitmap subtitles (PGS, DVD, DVB, XSUB) are decoded once and
// kept zlib-compressed; the visible one is scaled onto the canvas on demand.

#include "vdecoder.h"
#include "vd_internal.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avstring.h>
#include <libavutil/avutil.h>

#include <ass/ass.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define OPEN_END INT64_MAX
#define DEFAULT_DURATION_MS 5000

static const AVRational ms_tb = {1, 1000};

static void sub_err(char *err, int errlen, const char *what, int code) {
    char e[128];
    if (code) {
        vd_error_string(code, e, sizeof e);
        snprintf(err, (size_t)errlen, "%s: %s", what, e);
    } else {
        snprintf(err, (size_t)errlen, "%s", what);
    }
}

// ---------------------------------------------------------------------------------------------
// Source: demuxed packets

typedef struct {
    AVCodecParameters *par;
    AVRational tb;
    AVPacket **pkts;
    int n, cap;
    VDSubStreamInfo info;
} SubStream;

typedef struct {
    char *name;
    char *data;
    int size;
} FontFile;

struct VDSubSource {
    SubStream *st;
    int count;
    FontFile *fonts;
    int nfonts;
    int *map;    // file stream index -> index in st, or -1
    int map_len;
};

static int is_font_attachment(const AVStream *s) {
    const AVCodecParameters *p = s->codecpar;
    if (p->codec_type != AVMEDIA_TYPE_ATTACHMENT || !p->extradata || p->extradata_size <= 0) return 0;
    if (p->codec_id == AV_CODEC_ID_TTF || p->codec_id == AV_CODEC_ID_OTF) return 1;
    const AVDictionaryEntry *m = av_dict_get(s->metadata, "mimetype", NULL, 0);
    if (m && (strstr(m->value, "font") || strstr(m->value, "truetype") || strstr(m->value, "opentype"))) return 1;
    const AVDictionaryEntry *f = av_dict_get(s->metadata, "filename", NULL, 0);
    if (f) {
        const char *e = strrchr(f->value, '.');
        if (e && (!av_strcasecmp(e, ".ttf") || !av_strcasecmp(e, ".otf") || !av_strcasecmp(e, ".ttc"))) return 1;
    }
    return 0;
}

static void add_font(VDSubSource *s, const AVStream *st) {
    FontFile *nf = realloc(s->fonts, sizeof(FontFile) * (size_t)(s->nfonts + 1));
    if (!nf) return;
    s->fonts = nf;
    const AVDictionaryEntry *f = av_dict_get(st->metadata, "filename", NULL, 0);
    FontFile *ff = &s->fonts[s->nfonts];
    ff->name = strdup(f ? f->value : "attachment");
    ff->size = st->codecpar->extradata_size;
    ff->data = malloc((size_t)ff->size);
    if (!ff->name || !ff->data) { free(ff->name); free(ff->data); return; }
    memcpy(ff->data, st->codecpar->extradata, (size_t)ff->size);
    s->nfonts++;
}

VDSubSource *vd_sub_source_begin(AVFormatContext *fmt) {
    VDSubSource *s = calloc(1, sizeof *s);
    if (!s) return NULL;
    unsigned n = fmt->nb_streams;
    s->map_len = (int)n;
    s->map = malloc(sizeof(int) * (n ? n : 1));
    s->st = calloc(n ? n : 1, sizeof(SubStream));
    if (!s->map || !s->st) { vd_sub_source_free(s); return NULL; }
    for (unsigned i = 0; i < n; i++) {
        AVStream *st = fmt->streams[i];
        s->map[i] = -1;
        if (is_font_attachment(st)) { add_font(s, st); continue; }
        if (st->codecpar->codec_type != AVMEDIA_TYPE_SUBTITLE) continue;
        if (!avcodec_find_decoder(st->codecpar->codec_id)) continue;
        SubStream *ss = &s->st[s->count];
        ss->par = avcodec_parameters_alloc();
        if (!ss->par || avcodec_parameters_copy(ss->par, st->codecpar) < 0) {
            avcodec_parameters_free(&ss->par);
            continue;
        }
        ss->tb = st->time_base;
        VDSubStreamInfo *in = &ss->info;
        in->stream_index = (int)i;
        const AVCodecDescriptor *cd = avcodec_descriptor_get(st->codecpar->codec_id);
        in->bitmap = cd && (cd->props & AV_CODEC_PROP_BITMAP_SUB) ? 1 : 0;
        in->flags = ((st->disposition & AV_DISPOSITION_DEFAULT) ? VD_SUB_DEFAULT : 0) |
                    ((st->disposition & AV_DISPOSITION_FORCED) ? VD_SUB_FORCED : 0) |
                    ((st->disposition & AV_DISPOSITION_HEARING_IMPAIRED) ? VD_SUB_HEARING_IMPAIRED : 0);
        snprintf(in->codec, sizeof in->codec, "%s", cd ? cd->name : "?");
        const AVDictionaryEntry *lang = av_dict_get(st->metadata, "language", NULL, 0);
        const AVDictionaryEntry *title = av_dict_get(st->metadata, "title", NULL, 0);
        snprintf(in->language, sizeof in->language, "%s", lang ? lang->value : "");
        snprintf(in->title, sizeof in->title, "%s", title ? title->value : "");
        st->discard = AVDISCARD_DEFAULT;
        s->map[i] = s->count++;
    }
    return s;
}

void vd_sub_source_add_packet(VDSubSource *s, const AVPacket *pkt) {
    if (!s || pkt->stream_index < 0 || pkt->stream_index >= s->map_len) return;
    int k = s->map[pkt->stream_index];
    if (k < 0) return;
    SubStream *ss = &s->st[k];
    if (ss->n == ss->cap) {
        int cap = ss->cap ? ss->cap * 2 : 256;
        AVPacket **np = realloc(ss->pkts, sizeof(AVPacket *) * (size_t)cap);
        if (!np) return;
        ss->pkts = np;
        ss->cap = cap;
    }
    AVPacket *c = av_packet_clone(pkt);
    if (c) ss->pkts[ss->n++] = c;
}

static void free_stream(SubStream *ss) {
    for (int j = 0; j < ss->n; j++) av_packet_free(&ss->pkts[j]);
    free(ss->pkts);
    avcodec_parameters_free(&ss->par);
    memset(ss, 0, sizeof *ss);
}

VDSubSource *vd_sub_source_finish(VDSubSource *s) {
    if (!s) return NULL;
    int w = 0;
    for (int i = 0; i < s->count; i++) {
        if (s->st[i].n == 0) { free_stream(&s->st[i]); continue; }
        s->st[i].info.packets = s->st[i].n;
        if (w != i) { s->st[w] = s->st[i]; memset(&s->st[i], 0, sizeof s->st[i]); }
        w++;
    }
    s->count = w;
    free(s->map);
    s->map = NULL;
    s->map_len = 0;
    if (s->count == 0) { vd_sub_source_free(s); return NULL; }
    return s;
}

void vd_sub_source_free(VDSubSource *s) {
    if (!s) return;
    for (int i = 0; i < s->count; i++) free_stream(&s->st[i]);
    free(s->st);
    for (int i = 0; i < s->nfonts; i++) { free(s->fonts[i].name); free(s->fonts[i].data); }
    free(s->fonts);
    free(s->map);
    free(s);
}

int vd_sub_source_count(const VDSubSource *s) { return s->count; }

void vd_sub_source_stream(const VDSubSource *s, int i, VDSubStreamInfo *info) {
    if (i < 0 || i >= s->count) { memset(info, 0, sizeof *info); return; }
    *info = s->st[i].info;
}

VDSubSource *vd_sub_source_open(const char *path, char *err, int errlen) {
    AVFormatContext *fmt = NULL;
    int r = avformat_open_input(&fmt, path, NULL, NULL);
    if (r < 0) { sub_err(err, errlen, "cannot open subtitle file", r); return NULL; }
    avformat_find_stream_info(fmt, NULL); // best effort: text subtitle demuxers need nothing more
    for (unsigned i = 0; i < fmt->nb_streams; i++) fmt->streams[i]->discard = AVDISCARD_ALL;
    VDSubSource *s = vd_sub_source_begin(fmt);
    if (!s) { avformat_close_input(&fmt); sub_err(err, errlen, "out of memory", 0); return NULL; }
    AVPacket *pkt = av_packet_alloc();
    while (pkt) {
        r = av_read_frame(fmt, pkt);
        if (r == AVERROR(EAGAIN)) continue;
        if (r < 0) break;
        vd_sub_source_add_packet(s, pkt);
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    avformat_close_input(&fmt);
    s = vd_sub_source_finish(s);
    if (!s) sub_err(err, errlen, "no subtitles found in the file", 0);
    return s;
}

// ---------------------------------------------------------------------------------------------
// Track: decoded events

typedef struct {
    int x, y, w, h;
    uint32_t pal[256];   // premultiplied BGRA (little-endian 0xAARRGGBB)
    uint8_t *z;          // zlib-compressed palette indices, w * h
    unsigned long zlen;
} BRect;

typedef struct {
    int64_t start, end;
    int n;
    BRect *r;
} BEvent;

typedef struct {
    int64_t start, end;
    char *text;
} TEvent;

struct VDSubTrack {
    int bitmap;
    int video_w, video_h;

    ASS_Library *lib;
    ASS_Renderer *rend;
    ASS_Track *track;

    BEvent *ev;
    int nev;
    int canvas_w, canvas_h;

    int have_last;
    int last_w, last_h, last_event;
    double last_scale;
};

static void ass_quiet(int level, const char *fmt, va_list va, void *data) {
    (void)level; (void)fmt; (void)va; (void)data;
}

static int cmp_tevent(const void *a, const void *b) {
    const TEvent *x = a, *y = b;
    return x->start < y->start ? -1 : x->start > y->start;
}

static int cmp_bevent(const void *a, const void *b) {
    const BEvent *x = a, *y = b;
    return x->start < y->start ? -1 : x->start > y->start;
}

// Style used for subtitles that carry no styling of their own (SRT, WebVTT, SAMI, ...): mpv / IINA
// defaults (font size 55 at 720 lines, 3 px black outline, no shadow, 22 px bottom margin).
static char *plain_header(int video_w, int video_h) {
    int play_x = video_h > 0 ? (int)lround(720.0 * video_w / video_h) : 1280;
    if (play_x <= 0) play_x = 1280;
    char *h = malloc(2048);
    if (!h) return NULL;
    snprintf(h, 2048,
             "[Script Info]\n"
             "ScriptType: v4.00+\n"
             "PlayResX: %d\n"
             "PlayResY: 720\n"
             "ScaledBorderAndShadow: yes\n"
             "WrapStyle: 0\n"
             "\n"
             "[V4+ Styles]\n"
             "Format: Name, Fontname, Fontsize, PrimaryColour, SecondaryColour, OutlineColour, BackColour, "
             "Bold, Italic, Underline, StrikeOut, ScaleX, ScaleY, Spacing, Angle, BorderStyle, Outline, Shadow, "
             "Alignment, MarginL, MarginR, MarginV, Encoding\n"
             "Style: Default,Helvetica Neue,55,&H00FFFFFF,&H000000FF,&H00000000,&H80000000,"
             "0,0,0,0,100,100,0,0,1,3,0,2,25,25,22,1\n"
             "\n"
             "[Events]\n"
             "Format: Layer, Start, End, Style, Name, MarginL, MarginR, MarginV, Effect, Text\n",
             play_x);
    return h;
}

static void free_bevents(BEvent *ev, int n) {
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < ev[i].n; j++) free(ev[i].r[j].z);
        free(ev[i].r);
    }
    free(ev);
}

// Adds the bitmap rectangles of one decoded subtitle as a new event.
static int add_bitmap_event(VDSubTrack *t, int *cap, const AVSubtitle *sub, int64_t start, int64_t end) {
    int cnt = 0;
    for (unsigned i = 0; i < sub->num_rects; i++) {
        const AVSubtitleRect *r = sub->rects[i];
        if (r->type == SUBTITLE_BITMAP && r->w > 0 && r->h > 0 && r->data[0] && r->data[1]) cnt++;
    }
    if (!cnt) return 0;
    if (t->nev == *cap) {
        int nc = *cap ? *cap * 2 : 256;
        BEvent *ne = realloc(t->ev, sizeof(BEvent) * (size_t)nc);
        if (!ne) return AVERROR(ENOMEM);
        t->ev = ne;
        *cap = nc;
    }
    BEvent *e = &t->ev[t->nev];
    e->start = start;
    e->end = end;
    e->n = 0;
    e->r = calloc((size_t)cnt, sizeof(BRect));
    if (!e->r) return AVERROR(ENOMEM);
    for (unsigned i = 0; i < sub->num_rects; i++) {
        const AVSubtitleRect *r = sub->rects[i];
        if (!(r->type == SUBTITLE_BITMAP && r->w > 0 && r->h > 0 && r->data[0] && r->data[1])) continue;
        BRect *b = &e->r[e->n];
        b->x = r->x; b->y = r->y; b->w = r->w; b->h = r->h;
        const uint32_t *pal = (const uint32_t *)r->data[1];
        int nc = r->nb_colors > 0 && r->nb_colors <= 256 ? r->nb_colors : 256;
        for (int c = 0; c < 256; c++) {
            uint32_t v = c < nc ? pal[c] : 0;
            uint32_t a = v >> 24, rr = (v >> 16) & 255, g = (v >> 8) & 255, bb = v & 255;
            rr = (rr * a + 127) / 255; g = (g * a + 127) / 255; bb = (bb * a + 127) / 255;
            b->pal[c] = (a << 24) | (rr << 16) | (g << 8) | bb;
        }
        size_t raw_len = (size_t)r->w * (size_t)r->h;
        uint8_t *raw = malloc(raw_len);
        if (!raw) continue;
        for (int y = 0; y < r->h; y++) memcpy(raw + (size_t)y * r->w, r->data[0] + (size_t)y * r->linesize[0], (size_t)r->w);
        uLongf zl = compressBound((uLong)raw_len);
        b->z = malloc(zl);
        if (b->z && compress2(b->z, &zl, raw, (uLong)raw_len, 1) == Z_OK) {
            b->zlen = zl;
            uint8_t *shrunk = realloc(b->z, zl ? zl : 1);
            if (shrunk) b->z = shrunk;
            e->n++;
        } else {
            free(b->z);
            b->z = NULL;
        }
        free(raw);
    }
    if (e->n == 0) { free(e->r); return 0; }
    t->nev++;
    return 0;
}

VDSubTrack *vd_sub_track_create(const VDSubSource *s, int i, int video_w, int video_h, char *err, int errlen) {
    if (i < 0 || i >= s->count) { sub_err(err, errlen, "no such subtitle stream", 0); return NULL; }
    const SubStream *ss = &s->st[i];
    const AVCodec *codec = avcodec_find_decoder(ss->par->codec_id);
    if (!codec) { sub_err(err, errlen, "no decoder for this subtitle format", 0); return NULL; }
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) { sub_err(err, errlen, "out of memory", 0); return NULL; }
    int r = avcodec_parameters_to_context(ctx, ss->par);
    if (r >= 0) {
        ctx->pkt_timebase = ss->tb;
        r = avcodec_open2(ctx, codec, NULL);
    }
    if (r < 0) { avcodec_free_context(&ctx); sub_err(err, errlen, "cannot open subtitle decoder", r); return NULL; }

    VDSubTrack *t = calloc(1, sizeof *t);
    if (!t) { avcodec_free_context(&ctx); sub_err(err, errlen, "out of memory", 0); return NULL; }
    t->bitmap = ss->info.bitmap;
    t->video_w = video_w > 0 ? video_w : 1920;
    t->video_h = video_h > 0 ? video_h : 1080;

    TEvent *tev = NULL;
    int ntev = 0, tcap = 0, bcap = 0;
    r = 0;
    for (int k = 0; k < ss->n && r >= 0; k++) {
        AVPacket *p = ss->pkts[k];
        int64_t ts = p->pts != AV_NOPTS_VALUE ? p->pts : p->dts;
        if (ts == AV_NOPTS_VALUE) continue;
        AVSubtitle sub;
        memset(&sub, 0, sizeof sub);
        int got = 0;
        if (avcodec_decode_subtitle2(ctx, &sub, &got, p) < 0 || !got) continue;
        int64_t base = av_rescale_q(ts, ss->tb, ms_tb);
        int64_t start = base + sub.start_display_time;
        int64_t end = OPEN_END;
        if (sub.end_display_time != UINT32_MAX && sub.end_display_time > sub.start_display_time)
            end = base + sub.end_display_time;
        else if (p->duration > 0)
            end = base + av_rescale_q(p->duration, ss->tb, ms_tb);

        if (t->bitmap) {
            // A new picture (or an empty "clear" one) ends the previous picture if its end is unknown.
            if (t->nev > 0 && t->ev[t->nev - 1].end == OPEN_END)
                t->ev[t->nev - 1].end = start > t->ev[t->nev - 1].start ? start : t->ev[t->nev - 1].start;
            r = add_bitmap_event(t, &bcap, &sub, start, end);
        } else {
            for (unsigned j = 0; j < sub.num_rects; j++) {
                const AVSubtitleRect *rc = sub.rects[j];
                if (rc->type != SUBTITLE_ASS || !rc->ass) continue;
                if (ntev == tcap) {
                    int nc = tcap ? tcap * 2 : 512;
                    TEvent *ne = realloc(tev, sizeof(TEvent) * (size_t)nc);
                    if (!ne) { r = AVERROR(ENOMEM); break; }
                    tev = ne;
                    tcap = nc;
                }
                tev[ntev].start = start;
                tev[ntev].end = end;
                tev[ntev].text = strdup(rc->ass);
                if (tev[ntev].text) ntev++;
            }
        }
        avsubtitle_free(&sub);
    }

    if (r < 0) {
        for (int k = 0; k < ntev; k++) free(tev[k].text);
        free(tev);
        free_bevents(t->ev, t->nev);
        free(t);
        avcodec_free_context(&ctx);
        sub_err(err, errlen, "cannot decode subtitles", r);
        return NULL;
    }

    if (t->bitmap) {
        qsort(t->ev, (size_t)t->nev, sizeof(BEvent), cmp_bevent);
        for (int k = 0; k < t->nev; k++)
            if (t->ev[k].end == OPEN_END) t->ev[k].end = t->ev[k].start + DEFAULT_DURATION_MS;
        // Canvas the rectangles are positioned on.
        int cw = ctx->width > 0 ? ctx->width : ss->par->width;
        int ch = ctx->height > 0 ? ctx->height : ss->par->height;
        if (cw <= 0 || ch <= 0) { cw = t->video_w; ch = t->video_h; }
        int mx = 0, my = 0;
        for (int k = 0; k < t->nev; k++)
            for (int j = 0; j < t->ev[k].n; j++) {
                const BRect *b = &t->ev[k].r[j];
                if (b->x + b->w > mx) mx = b->x + b->w;
                if (b->y + b->h > my) my = b->y + b->h;
            }
        if (mx > cw || my > ch) {
            if (t->video_w >= mx && t->video_h >= my) { cw = t->video_w; ch = t->video_h; }
            else { cw = mx > cw ? mx : cw; ch = my > ch ? my : ch; }
        }
        t->canvas_w = cw;
        t->canvas_h = ch;
        avcodec_free_context(&ctx);
        return t;
    }

    // Text: fill in unknown durations (until the next cue), then hand everything to libass.
    qsort(tev, (size_t)ntev, sizeof(TEvent), cmp_tevent);
    for (int k = 0; k < ntev; k++) {
        if (tev[k].end != OPEN_END) continue;
        int64_t next = tev[k].start + DEFAULT_DURATION_MS;
        for (int m = k + 1; m < ntev; m++)
            if (tev[m].start > tev[k].start) { if (tev[m].start < next) next = tev[m].start; break; }
        tev[k].end = next;
    }

    t->lib = ass_library_init();
    if (t->lib) {
        ass_set_message_cb(t->lib, ass_quiet, NULL);
        ass_set_extract_fonts(t->lib, 1);
        for (int k = 0; k < s->nfonts; k++) ass_add_font(t->lib, s->fonts[k].name, s->fonts[k].data, s->fonts[k].size);
        t->rend = ass_renderer_init(t->lib);
        t->track = ass_new_track(t->lib);
    }
    if (!t->lib || !t->rend || !t->track) {
        for (int k = 0; k < ntev; k++) free(tev[k].text);
        free(tev);
        avcodec_free_context(&ctx);
        vd_sub_track_free(t);
        sub_err(err, errlen, "cannot initialise libass", 0);
        return NULL;
    }
#if defined(__APPLE__)
    const char *family = "Helvetica Neue";
#elif defined(_WIN32)
    const char *family = "Arial";
#else
    const char *family = "sans-serif";
#endif
    ass_set_fonts(t->rend, NULL, family, ASS_FONTPROVIDER_AUTODETECT, NULL, 1);
    ass_set_hinting(t->rend, ASS_HINTING_NONE);
    ass_set_storage_size(t->rend, t->video_w, t->video_h);
    ass_set_check_readorder(t->track, 0);

    enum AVCodecID id = ss->par->codec_id;
    if ((id == AV_CODEC_ID_ASS || id == AV_CODEC_ID_SSA) && ss->par->extradata && ss->par->extradata_size > 0) {
        ass_process_codec_private(t->track, (const char *)ss->par->extradata, ss->par->extradata_size);
    } else {
        char *h = plain_header(t->video_w, t->video_h);
        if (h) { ass_process_codec_private(t->track, h, (int)strlen(h)); free(h); }
    }
    for (int k = 0; k < ntev; k++) {
        int64_t dur = tev[k].end - tev[k].start;
        if (dur > 0) ass_process_chunk(t->track, tev[k].text, (int)strlen(tev[k].text), tev[k].start, dur);
        free(tev[k].text);
    }
    free(tev);
    avcodec_free_context(&ctx);

    // Load the fonts now (on the caller's background thread) by rendering a few cues small: the
    // first use of a font, especially a fallback font for CJK text, costs tens of milliseconds and
    // would otherwise stall the first subtitle shown during playback.
    int ne = t->track->n_events;
    if (ne > 0) {
        ass_set_frame_size(t->rend, 640, 360);
        int samples = ne < 12 ? ne : 12;
        for (int k = 0; k < samples; k++) {
            const ASS_Event *e = &t->track->events[(int)((int64_t)k * ne / samples)];
            int change;
            ass_render_frame(t->rend, t->track, e->Start + e->Duration / 2, &change);
        }
    }
    t->have_last = 0;
    return t;
}

void vd_sub_track_free(VDSubTrack *t) {
    if (!t) return;
    if (t->track) ass_free_track(t->track);
    if (t->rend) ass_renderer_done(t->rend);
    if (t->lib) ass_library_done(t->lib);
    free_bevents(t->ev, t->nev);
    free(t);
}

int vd_sub_track_event_count(const VDSubTrack *t) {
    return t->bitmap ? t->nev : (t->track ? t->track->n_events : 0);
}

void vd_sub_track_invalidate(VDSubTrack *t) { t->have_last = 0; }

// ---------------------------------------------------------------------------------------------
// Rendering

static void blend_over(uint8_t *p, uint32_t b, uint32_t g, uint32_t r, uint32_t a) {
    // src premultiplied (b, g, r <= a), dst premultiplied BGRA
    uint32_t inv = 255 - a;
    p[0] = (uint8_t)(b + (p[0] * inv + 127) / 255);
    p[1] = (uint8_t)(g + (p[1] * inv + 127) / 255);
    p[2] = (uint8_t)(r + (p[2] * inv + 127) / 255);
    p[3] = (uint8_t)(a + (p[3] * inv + 127) / 255);
}

static int render_text(VDSubTrack *t, int64_t time_ms, int W, int H, double scale, VDSubImage *img, uint8_t **pixels) {
    int resized = !t->have_last || t->last_w != W || t->last_h != H || t->last_scale != scale;
    if (resized) {
        ass_set_frame_size(t->rend, W, H);
        ass_set_font_scale(t->rend, scale);
    }
    int change = 0;
    ASS_Image *list = ass_render_frame(t->rend, t->track, (long long)time_ms, &change);
    if (!resized && change == 0) return 0;
    t->have_last = 1;
    t->last_w = W; t->last_h = H; t->last_scale = scale;
    img->changed = 1;

    int x0 = W, y0 = H, x1 = 0, y1 = 0;
    for (ASS_Image *im = list; im; im = im->next) {
        if (im->w <= 0 || im->h <= 0 || (im->color & 255) == 255) continue;
        if (im->dst_x < x0) x0 = im->dst_x;
        if (im->dst_y < y0) y0 = im->dst_y;
        if (im->dst_x + im->w > x1) x1 = im->dst_x + im->w;
        if (im->dst_y + im->h > y1) y1 = im->dst_y + im->h;
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    if (x1 <= x0 || y1 <= y0) return 0;
    int bw = x1 - x0, bh = y1 - y0;
    uint8_t *out = calloc((size_t)bw * (size_t)bh, 4);
    if (!out) return AVERROR(ENOMEM);
    for (ASS_Image *im = list; im; im = im->next) {
        if (im->w <= 0 || im->h <= 0) continue;
        uint32_t c = im->color;
        uint32_t cr = c >> 24, cg = (c >> 16) & 255, cb = (c >> 8) & 255, ca = 255 - (c & 255);
        if (!ca) continue;
        for (int y = 0; y < im->h; y++) {
            int oy = im->dst_y + y;
            if (oy < y0 || oy >= y1) continue;
            const uint8_t *src = im->bitmap + (size_t)y * im->stride;
            uint8_t *row = out + ((size_t)(oy - y0) * bw) * 4;
            for (int x = 0; x < im->w; x++) {
                uint32_t m = src[x];
                if (!m) continue;
                int ox = im->dst_x + x;
                if (ox < x0 || ox >= x1) continue;
                uint32_t a = (m * ca + 127) / 255;
                blend_over(row + (size_t)(ox - x0) * 4, (cb * a + 127) / 255, (cg * a + 127) / 255, (cr * a + 127) / 255, a);
            }
        }
    }
    img->x = x0; img->y = y0; img->w = bw; img->h = bh;
    *pixels = out;
    return 0;
}

// Index of the bitmap event shown at time_ms (the latest one started), or -1.
static int bitmap_event_at(const VDSubTrack *t, int64_t time_ms) {
    int k = -1;
    for (int i = 0; i < t->nev && t->ev[i].start <= time_ms; i++)
        if (time_ms < t->ev[i].end) k = i;
    return k;
}

static int render_bitmap(VDSubTrack *t, int64_t time_ms, int W, int H, VDSubImage *img, uint8_t **pixels) {
    int k = bitmap_event_at(t, time_ms);
    if (t->have_last && t->last_event == k && t->last_w == W && t->last_h == H) return 0;
    t->have_last = 1;
    t->last_event = k; t->last_w = W; t->last_h = H;
    img->changed = 1;
    if (k < 0) return 0;
    const BEvent *e = &t->ev[k];

    // Canvas -> output mapping: stretch like the video when the canvas has the video's shape,
    // otherwise fit it (e.g. 1080p Blu-ray subtitles on a video with the black bars cropped).
    double cw = t->canvas_w, ch = t->canvas_h, sx, sy, ox = 0, oy = 0;
    double ca = cw / ch, va = (double)t->video_w / t->video_h;
    if (fabs(ca / va - 1) < 0.01) {
        sx = W / cw; sy = H / ch;
    } else {
        double s = fmin(W / cw, H / ch);
        sx = sy = s;
        ox = (W - cw * s) / 2; oy = (H - ch * s) / 2;
    }
    int x0 = W, y0 = H, x1 = 0, y1 = 0;
    for (int j = 0; j < e->n; j++) {
        const BRect *b = &e->r[j];
        int a0 = (int)floor(ox + b->x * sx), b0 = (int)floor(oy + b->y * sy);
        int a1 = (int)ceil(ox + (b->x + b->w) * sx), b1 = (int)ceil(oy + (b->y + b->h) * sy);
        if (a0 < x0) x0 = a0;
        if (b0 < y0) y0 = b0;
        if (a1 > x1) x1 = a1;
        if (b1 > y1) y1 = b1;
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > W) x1 = W;
    if (y1 > H) y1 = H;
    if (x1 <= x0 || y1 <= y0) return 0;
    int bw = x1 - x0, bh = y1 - y0;
    uint8_t *out = calloc((size_t)bw * (size_t)bh, 4);
    if (!out) return AVERROR(ENOMEM);

    for (int j = 0; j < e->n; j++) {
        const BRect *b = &e->r[j];
        uLongf len = (uLongf)b->w * (uLongf)b->h;
        uint8_t *idx = malloc(len);
        if (!idx) continue;
        if (uncompress(idx, &len, b->z, b->zlen) != Z_OK) { free(idx); continue; }
        double rx = ox + b->x * sx, ry = oy + b->y * sy;
        int a0 = (int)floor(rx), b0 = (int)floor(ry);
        int a1 = (int)ceil(ox + (b->x + b->w) * sx), b1 = (int)ceil(oy + (b->y + b->h) * sy);
        if (a0 < x0) a0 = x0;
        if (b0 < y0) b0 = y0;
        if (a1 > x1) a1 = x1;
        if (b1 > y1) b1 = y1;
        for (int py = b0; py < b1; py++) {
            double v = (py + 0.5 - ry) / sy - 0.5;
            int v0 = (int)floor(v);
            double fv = v - v0;
            uint8_t *row = out + ((size_t)(py - y0) * bw) * 4;
            for (int px = a0; px < a1; px++) {
                double u = (px + 0.5 - rx) / sx - 0.5;
                int u0 = (int)floor(u);
                double fu = u - u0;
                double acc[4] = {0, 0, 0, 0};
                for (int dy = 0; dy < 2; dy++) {
                    int sy_ = v0 + dy;
                    if (sy_ < 0 || sy_ >= b->h) continue;
                    double wy = dy ? fv : 1 - fv;
                    for (int dx = 0; dx < 2; dx++) {
                        int sx_ = u0 + dx;
                        if (sx_ < 0 || sx_ >= b->w) continue;
                        double wgt = wy * (dx ? fu : 1 - fu);
                        if (wgt <= 0) continue;
                        uint32_t c = b->pal[idx[(size_t)sy_ * b->w + sx_]];
                        acc[0] += wgt * (c & 255);
                        acc[1] += wgt * ((c >> 8) & 255);
                        acc[2] += wgt * ((c >> 16) & 255);
                        acc[3] += wgt * (c >> 24);
                    }
                }
                uint32_t a = (uint32_t)lround(acc[3]);
                if (!a) continue;
                uint32_t cb = (uint32_t)lround(acc[0]), cg = (uint32_t)lround(acc[1]), cr = (uint32_t)lround(acc[2]);
                if (a > 255) a = 255;
                if (cb > a) cb = a;
                if (cg > a) cg = a;
                if (cr > a) cr = a;
                blend_over(row + (size_t)(px - x0) * 4, cb, cg, cr, a);
            }
        }
        free(idx);
    }
    img->x = x0; img->y = y0; img->w = bw; img->h = bh;
    *pixels = out;
    return 0;
}

int vd_sub_render(VDSubTrack *t, int64_t time_ms, int canvas_w, int canvas_h, double font_scale,
                  VDSubImage *img, uint8_t **pixels) {
    memset(img, 0, sizeof *img);
    *pixels = NULL;
    if (canvas_w <= 0 || canvas_h <= 0) return 0;
    if (font_scale <= 0) font_scale = 1;
    return t->bitmap ? render_bitmap(t, time_ms, canvas_w, canvas_h, img, pixels)
                     : render_text(t, time_ms, canvas_w, canvas_h, font_scale, img, pixels);
}

// ---------------------------------------------------------------------------------------------
// Cue queries

// Plain text of an ASS event: override blocks removed, \N -> " / ". Drawings ({\p1}) give "".
static void plain_text(const char *in, char *out, size_t outlen) {
    size_t o = 0;
    int last_space = 1;
    if (outlen == 0) return;
    for (const char *p = in; *p && o + 4 < outlen; p++) {
        if (*p == '{') {
            const char *e = strchr(p, '}');
            if (!e) break;
            for (const char *q = p; q < e; q++)
                if (q[0] == '\\' && q[1] == 'p' && q[2] >= '1' && q[2] <= '9') { out[0] = 0; return; }
            p = e;
            continue;
        }
        if (*p == '\\' && (p[1] == 'N' || p[1] == 'n')) {
            while (o > 0 && out[o - 1] == ' ') o--;
            if (o > 0) { memcpy(out + o, " / ", 3); o += 3; }
            last_space = 1;
            p++;
            continue;
        }
        if (*p == '\\' && p[1] == 'h') { if (!last_space) { out[o++] = ' '; last_space = 1; } p++; continue; }
        char c = *p == '\n' || *p == '\r' || *p == '\t' ? ' ' : *p;
        if (c == ' ') { if (last_space) continue; last_space = 1; } else last_space = 0;
        out[o++] = c;
    }
    while (o > 0 && out[o - 1] == ' ') o--;
    out[o] = 0;
}

int vd_sub_cues_at(const VDSubTrack *t, int64_t time_ms, int64_t *start_ms, int64_t *end_ms, char *text, int textlen) {
    if (textlen > 0) text[0] = 0;
    *start_ms = *end_ms = 0;
    if (t->bitmap) {
        int k = bitmap_event_at(t, time_ms);
        if (k < 0) return 0;
        *start_ms = t->ev[k].start;
        *end_ms = t->ev[k].end;
        return 1;
    }
    int n = 0;
    size_t used = 0;
    char buf[2048];
    for (int i = 0; i < t->track->n_events; i++) {
        const ASS_Event *e = &t->track->events[i];
        if (!(e->Start <= time_ms && time_ms < e->Start + e->Duration)) continue;
        plain_text(e->Text ? e->Text : "", buf, sizeof buf);
        if (!buf[0]) continue;
        if (n == 0 || e->Start > *start_ms) { *start_ms = e->Start; *end_ms = e->Start + e->Duration; }
        if (textlen > 0) {
            int w = snprintf(text + used, (size_t)textlen - used, "%s%s", n ? " | " : "", buf);
            if (w > 0) used += (size_t)w;
            if (used >= (size_t)textlen) used = (size_t)textlen - 1;
        }
        n++;
    }
    return n;
}

int vd_sub_step(const VDSubTrack *t, int64_t time_ms, int dir, int64_t *out_ms) {
    int found = 0;
    int64_t best = 0;
    int n = t->bitmap ? t->nev : t->track->n_events;
    int64_t limit = time_ms;
    if (dir < 0) {
        // Skip the cue(s) on screen: "previous" goes to the one before them.
        for (int i = 0; i < n; i++) {
            int64_t s = t->bitmap ? t->ev[i].start : t->track->events[i].Start;
            int64_t e = t->bitmap ? t->ev[i].end : s + t->track->events[i].Duration;
            if (s <= time_ms && time_ms < e && s < limit) limit = s;
        }
    }
    for (int i = 0; i < n; i++) {
        int64_t s = t->bitmap ? t->ev[i].start : t->track->events[i].Start;
        if (dir > 0 ? (s > time_ms && (!found || s < best)) : (s < limit && (!found || s > best))) {
            best = s;
            found = 1;
        }
    }
    if (found) *out_ms = best;
    return found;
}
