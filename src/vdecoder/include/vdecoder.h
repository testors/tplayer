#pragma once
// VDecoder: a small C layer over FFmpeg tailored for frame-accurate random access.
//
//  * vd_scan_packets  - reads every packet of the video stream (no decoding) so the caller
//                       can build an exact presentation-order frame index.
//  * vd_seek_keyframe - positions the demuxer exactly on a given keyframe packet (verified by
//                       its timestamps, with automatic back-off when the demuxer lands late).
//  * vd_decode_next   - returns decoded frames in presentation order as VDImages (software
//                       decoding with all cores: it seeks several times faster than hwaccel paths
//                       and never returns another frame's picture after a seek).

#include <stdint.h>

#ifndef __clang__
#define _Nullable
#define _Nonnull
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define VD_NOPTS ((int64_t)0x8000000000000000ULL)

typedef struct VDDecoder VDDecoder;

typedef struct {
    int stream_index;
    int width, height;
    int sar_num, sar_den;
    int tb_num, tb_den;          // stream time base
    int fr_num, fr_den;          // average frame rate (0/0 if unknown)
    int64_t start_time;          // stream start time in time base units (VD_NOPTS if unknown)
    int64_t duration;            // stream duration in time base units (VD_NOPTS if unknown)
    int64_t nb_frames;           // frame count from the container header (0 if unknown)
    int64_t bit_rate;
    int64_t file_size;
    char codec_name[64];
    char codec_long_name[128];
    char format_name[64];
    char pix_fmt[48];            // source pixel format
    char color_desc[96];         // e.g. "bt709/tv"
    int64_t format_start_us;     // container start time in microseconds (VD_NOPTS if unknown)
    int64_t format_duration_us;  // container duration in microseconds (VD_NOPTS if unknown)
    int hw_requested;            // hardware decoding was requested (vd_open_ex)
} VDStreamInfo;

enum {
    VD_PKT_KEY = 1,
    VD_PKT_DISCARD = 4,          // packet is decoded but its frame is not presented (edit lists)
};

typedef struct {
    int64_t pts;
    int64_t dts;
    int64_t pos;
    int32_t size;
    int32_t flags;
} VDPacketInfo;

// Called on the scanning thread about every 512 packets with the progress (0...1) and the video packets
// read so far, in file order (valid during the call only). Return non-zero to cancel the scan.
typedef int (*VDProgressCallback)(void *_Nullable ctx, double fraction, const VDPacketInfo *_Nonnull packets,
                                  int64_t count);

// Scans all packets of `stream_index` using a private demuxer instance.
// On success returns 0 and *out (malloc'ed, free with vd_free) holds *count entries in file order.
int vd_scan_packets(const char *_Nonnull path, int stream_index,
                    VDPacketInfo *_Nullable *_Nonnull out, int64_t *_Nonnull count,
                    VDProgressCallback _Nullable cb, void *_Nullable cb_ctx);
void vd_free(void *_Nullable p);

typedef struct VDSubSource VDSubSource;

// Same as vd_scan_packets, and also collects the packets of every decodable subtitle stream (plus
// font attachments) in the same pass. *subs is NULL when the file has no subtitles.
int vd_scan_packets_ex(const char *_Nonnull path, int stream_index,
                       VDPacketInfo *_Nullable *_Nonnull out, int64_t *_Nonnull count,
                       VDSubSource *_Nullable *_Nullable subs,
                       VDProgressCallback _Nullable cb, void *_Nullable cb_ctx);

// Opens the best video stream of a file (software decoding with all cores).
VDDecoder *_Nullable vd_open(const char *_Nonnull path, char *_Nonnull err, int errlen);
// Same; allow_hw tries the platform's hardware decoder (VideoToolbox, D3D11VA, VA-API) first. Only the
// verification tool uses it: hardware decoding seeks several times slower and returned wrong pictures
// after seeks into open-GOP H.264 in testing.
VDDecoder *_Nullable vd_open_ex(const char *_Nonnull path, int allow_hw, char *_Nonnull err, int errlen);
void vd_close(VDDecoder *_Nullable d);
void vd_get_info(VDDecoder *_Nonnull d, VDStreamInfo *_Nonnull info);

// Flushes the decoder and positions the demuxer so that the next packet fed to the decoder is the
// keyframe packet identified by (key_pts, key_dts). Returns 0 or a negative AVERROR.
int vd_seek_keyframe(VDDecoder *_Nonnull d, int64_t key_pts, int64_t key_dts);

typedef struct {
    int64_t pts;                 // presentation timestamp (best effort), stream time base
    int64_t pos;                 // file position of the packet this frame came from (-1 if unknown)
    int64_t duration;
    int pict_type;               // 'I', 'P', 'B', 'S', ... or '?'
    int key;
    int interlaced;
    int width, height;
    int corrupt;
    int hw;                      // 1 if this frame came from the hardware decoder
} VDFrameInfo;

// A decoded picture. YUV stays YUV, repacked bi-planar with the same chroma subsampling: NV12 / NV16 /
// NV24 (8 bit) or P010 / P210 / P410 (10 bit in the high bits of 16-bit words); everything else
// (RGB, palette, 4:1:1) becomes BGRA.
enum { VD_IMG_BGRA = 0, VD_IMG_BIPLANAR = 1 };

typedef struct {
    int format;                  // VD_IMG_*
    int width, height;
    int bits;                    // 8 or 10 (bi-planar)
    int shift_x, shift_y;        // chroma subsampling, log2 (bi-planar)
    int full_range;
    int matrix;                  // AVColorSpace to convert with (untagged: BT.709 for HD, BT.601 for SD)
    uint8_t *_Nullable data[2];  // luma, interleaved Cb/Cr (bi-planar) or BGRA pixels
    int linesize[2];
    int64_t bytes;               // memory held
    void *_Nullable priv;
} VDImage;

void vd_image_free(VDImage *_Nullable img);

// Decodes the next frame in presentation order.
// Returns 1 and a new image in *out (free with vd_image_free), 0 at end of stream, or a negative AVERROR.
int vd_decode_next(VDDecoder *_Nonnull d, VDFrameInfo *_Nonnull info, VDImage *_Nullable *_Nonnull out);

// Human readable description of the active decoder ("vp9 (software, 10 threads)").
void vd_decoder_description(VDDecoder *_Nonnull d, char *_Nonnull buf, int buflen);

void vd_error_string(int err, char *_Nonnull buf, int buflen);

// ---------------------------------------------------------------------------------------------
// Subtitles
//
// A VDSubSource holds the demuxed packets of the subtitle streams of one file (the video itself, or
// an external subtitle file). A VDSubTrack is one decoded stream: text subtitles are rendered with
// libass (as in mpv / IINA), bitmap subtitles (PGS, DVD, DVB) are scaled from their own canvas.
// Times are milliseconds on the source's own timeline.

enum { VD_SUB_DEFAULT = 1, VD_SUB_FORCED = 2, VD_SUB_HEARING_IMPAIRED = 4 };

typedef struct {
    int stream_index;            // stream number in its file
    int bitmap;                  // 1: picture based (PGS, DVD, DVB), 0: text
    int flags;                   // VD_SUB_*
    int64_t packets;
    char codec[32];
    char language[16];
    char title[128];
} VDSubStreamInfo;

// Reads every subtitle stream of a subtitle file (UTF-8 text, or a binary format such as .sup/.idx).
VDSubSource *_Nullable vd_sub_source_open(const char *_Nonnull path, char *_Nonnull err, int errlen);
void vd_sub_source_free(VDSubSource *_Nullable s);
int vd_sub_source_count(const VDSubSource *_Nonnull s);
void vd_sub_source_stream(const VDSubSource *_Nonnull s, int i, VDSubStreamInfo *_Nonnull info);

typedef struct VDSubTrack VDSubTrack;

// Decodes stream i of a source. video_w / video_h: storage size of the video.
VDSubTrack *_Nullable vd_sub_track_create(const VDSubSource *_Nonnull s, int i, int video_w, int video_h,
                                          char *_Nonnull err, int errlen);
void vd_sub_track_free(VDSubTrack *_Nullable t);
int vd_sub_track_event_count(const VDSubTrack *_Nonnull t);
// Forget the last rendered picture: the next vd_sub_render reports a change.
void vd_sub_track_invalidate(VDSubTrack *_Nonnull t);

typedef struct {
    int x, y, w, h;              // bounding box on the canvas in pixels, origin top-left (w == 0: empty)
    int changed;                 // 0: identical to the previous call, nothing returned
} VDSubImage;

// Renders what is visible at time_ms on a canvas of canvas_w x canvas_h pixels (the video picture).
// font_scale multiplies text sizes. When img->changed and the picture is not empty, *pixels receives
// a malloc'ed premultiplied BGRA bitmap of w x h pixels (stride w * 4); free it with vd_free.
int vd_sub_render(VDSubTrack *_Nonnull t, int64_t time_ms, int canvas_w, int canvas_h, double font_scale,
                  VDSubImage *_Nonnull img, uint8_t *_Nullable *_Nonnull pixels);

// Cues visible at time_ms. Returns their number; *start_ms / *end_ms describe the most recent one and
// text receives the text of all of them (styling removed; " / " between lines, " | " between cues).
int vd_sub_cues_at(const VDSubTrack *_Nonnull t, int64_t time_ms, int64_t *_Nonnull start_ms,
                   int64_t *_Nonnull end_ms, char *_Nonnull text, int textlen);

// Start of the next cue after time_ms (dir > 0), or of the previous one before the cue(s) visible at
// time_ms (dir < 0). Returns 1 and *out_ms, or 0 when there is none.
int vd_sub_step(const VDSubTrack *_Nonnull t, int64_t time_ms, int dir, int64_t *_Nonnull out_ms);

// ---------------------------------------------------------------------------------------------
// Audio (playback): one stream decoded to planar float stereo at the stream's sample rate.

typedef struct VDAudio VDAudio;

typedef struct {
    int stream_index;            // stream number in the file
    int sample_rate;             // source rate (vd_audio_info: output rate, the same)
    int channels;                // source channels (output is always stereo)
    int is_default;
    char codec[32];
    char language[16];
    char title[128];
    char layout[64];             // e.g. "stereo", "5.1(side)"
} VDAudioInfo;

// Lists the decodable audio streams (up to max). *best: index in out of the stream FFmpeg would pick.
int vd_audio_streams(const char *_Nonnull path, VDAudioInfo *_Nonnull out, int max, int *_Nonnull best);
// stream_index: file stream number, or -1 for the best one.
VDAudio *_Nullable vd_audio_open(const char *_Nonnull path, int stream_index, char *_Nonnull err, int errlen);
void vd_audio_close(VDAudio *_Nullable a);
void vd_audio_info(VDAudio *_Nonnull a, VDAudioInfo *_Nonnull info);
// The next read starts exactly at `seconds` (stream time).
int vd_audio_seek(VDAudio *_Nonnull a, double seconds);
// Reads up to max_frames samples per channel. Returns the count (0 at the end, < 0 on error);
// *pts = time of the first one in seconds (NAN if unknown).
int vd_audio_read(VDAudio *_Nonnull a, float *_Nonnull left, float *_Nonnull right, int max_frames,
                  double *_Nonnull pts);

#ifdef __cplusplus
}
#endif
