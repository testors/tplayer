#pragma once
// One audio stream decoded to planar float stereo.

#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "vdecoder.h"

namespace tp {

struct AudioStreamInfo {
    int streamIndex = 0;
    std::string codec, language, title, layout;
    int sampleRate = 0;
    int channels = 0;
    bool isDefault = false;

    /// e.g. "flac 48 kHz stereo"
    std::string summary() const;
};

class AudioDecoder {
public:
    /// Audio streams of a file and the index (in the list) of the one to play by default.
    static std::pair<std::vector<AudioStreamInfo>, std::optional<int>> streams(const std::string &path);

    /// Throws VideoError.
    AudioDecoder(const std::string &path, int streamIndex);
    ~AudioDecoder();
    AudioDecoder(const AudioDecoder &) = delete;
    AudioDecoder &operator=(const AudioDecoder &) = delete;

    AudioStreamInfo info;
    int sampleRate() const { return info.sampleRate; }
    /// The next read starts exactly at `seconds` (stream time).
    void seek(double seconds);
    /// Reads up to maxFrames samples per channel; 0 at the end. pts is NAN when unknown.
    int read(float *left, float *right, int maxFrames, double *pts);

private:
    VDAudio *h_;
};

} // namespace tp
