#include "AudioDecoder.h"

#include <cmath>

#include "Util.h"
#include "VideoSource.h"

namespace tp {

static AudioStreamInfo convert(const VDAudioInfo &i) {
    AudioStreamInfo a;
    a.streamIndex = i.stream_index;
    a.codec = i.codec;
    a.language = i.language;
    a.title = i.title;
    a.layout = i.layout;
    a.sampleRate = i.sample_rate;
    a.channels = i.channels;
    a.isDefault = i.is_default != 0;
    return a;
}

std::string AudioStreamInfo::summary() const {
    std::string khz = sampleRate % 1000 == 0 ? format("%d", sampleRate / 1000) : format("%.1f", double(sampleRate) / 1000);
    return format("%s %s kHz %s", codec.c_str(), khz.c_str(),
                  layout.empty() ? format("%d ch", channels).c_str() : layout.c_str());
}

std::pair<std::vector<AudioStreamInfo>, std::optional<int>> AudioDecoder::streams(const std::string &path) {
    VDAudioInfo buf[32];
    int best = -1;
    int n = vd_audio_streams(path.c_str(), buf, 32, &best);
    std::vector<AudioStreamInfo> out;
    for (int i = 0; i < n; i++) out.push_back(convert(buf[i]));
    std::optional<int> b;
    if (best >= 0 && best < int(out.size())) b = best;
    return {out, b};
}

AudioDecoder::AudioDecoder(const std::string &path, int streamIndex) {
    char err[256] = {0};
    h_ = vd_audio_open(path.c_str(), streamIndex, err, sizeof err);
    if (!h_) throw VideoError(VideoError::Open, std::string("Cannot open audio: ") + err);
    VDAudioInfo i;
    vd_audio_info(h_, &i);
    info = convert(i);
}

AudioDecoder::~AudioDecoder() { vd_audio_close(h_); }

void AudioDecoder::seek(double seconds) { vd_audio_seek(h_, seconds); }

int AudioDecoder::read(float *left, float *right, int maxFrames, double *pts) {
    *pts = NAN;
    int n = vd_audio_read(h_, left, right, maxFrames, pts);
    return n > 0 ? n : 0;
}

} // namespace tp
