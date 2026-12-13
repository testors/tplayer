#pragma once
// Private interfaces shared between the VDecoder C files.

#include "vdecoder.h"
#include <libavformat/avformat.h>

// Registers the decodable subtitle streams and font attachments of an opened file, and enables
// those streams for reading. Returns NULL when out of memory.
VDSubSource *vd_sub_source_begin(AVFormatContext *fmt);
// Keeps a reference to pkt if it belongs to a registered subtitle stream.
void vd_sub_source_add_packet(VDSubSource *s, const AVPacket *pkt);
// Drops streams without packets. Returns NULL (and frees s) if nothing is left.
VDSubSource *vd_sub_source_finish(VDSubSource *s);
