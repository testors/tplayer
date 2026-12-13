#pragma once
// An opened video: stream info, exact frame index and the decoder handle.

#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "MediaIndex.h"

namespace tp {

class SubtitleSource;

struct StreamInfo {
    int width = 0;
    int height = 0;
    double sampleAspect = 1;
    int timeBaseNum = 1;
    int timeBaseDen = 90000;
    std::optional<double> frameRate;
    std::string codecName;
    std::string codecLongName;
    std::string formatName;
    std::string pixelFormat;
    std::string colorDescription;
    std::string decoderDescription;
    int64_t bitRate = 0;
    int64_t fileSize = 0;
    int64_t headerFrameCount = 0;
    /// Container start time in seconds: time zero of external subtitle files.
    std::optional<double> containerStartTime;
};

class VideoError : public std::runtime_error {
public:
    enum Kind { Open, Scan, Cancelled };
    VideoError(Kind k, const std::string &msg) : std::runtime_error(msg), kind(k) {}
    Kind kind;
};

/// File extensions treated as video everywhere (open dialog, batch encoding, subtitle auto-load).
const std::vector<std::string> &videoFileExtensions();
/// One of those extensions or (macOS) any other the system types as a movie (public.movie).
bool isVideoFile(const std::string &path);

class VideoSource {
public:
    /// Opens the file (UTF-8 path) and scans every video packet. `progress` receives 0...1 and
    /// returns true to cancel. `allowHardware`: try the platform's hardware decoder (tests only).
    /// Throws VideoError.
    explicit VideoSource(const std::string &path, const std::function<bool(double)> &progress = {},
                         bool allowHardware = false);
    ~VideoSource();
    VideoSource(const VideoSource &) = delete;
    VideoSource &operator=(const VideoSource &) = delete;

    std::string path;
    StreamInfo info;
    std::unique_ptr<MediaIndex> index;
    /// Subtitle streams embedded in the file (collected while indexing).
    std::shared_ptr<SubtitleSource> subtitles;
    VDDecoder *decoder = nullptr; // owned; used by the decode engine's thread only
};

} // namespace tp
