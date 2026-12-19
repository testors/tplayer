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
    /// Length in seconds as the file's header tells it (0 if it does not): the video stream's, or the
    /// container's. Only a hint, for before the index is complete.
    double headerDuration = 0;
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
    struct Deferred {};
    /// Only opens the file (fast): `index` and `subtitles` stay empty until a scan() has run.
    VideoSource(const std::string &path, Deferred, bool allowHardware = false);
    ~VideoSource();
    VideoSource(const VideoSource &) = delete;
    VideoSource &operator=(const VideoSource &) = delete;

    struct ScanResult {
        std::shared_ptr<const MediaIndex> index;
        std::shared_ptr<SubtitleSource> subtitles;
    };
    /// Receives the progress (0...1) and, with `partials`, now and then a partial index of the frames
    /// numbered so far (null otherwise). Returns true to cancel.
    using ScanProgress = std::function<bool(double, std::shared_ptr<const MediaIndex>)>;
    /// Reads every video packet of the file with its own demuxer. Any thread: it only reads `path` and
    /// `info`, and sets nothing. Throws VideoError.
    ScanResult scan(const ScanProgress &progress = {}, bool partials = false) const;

    std::string path;
    StreamInfo info;
    /// Complete, or partial while the owner applies the results of a scan() as they come.
    std::shared_ptr<const MediaIndex> index;
    /// Subtitle streams embedded in the file (collected while indexing).
    std::shared_ptr<SubtitleSource> subtitles;
    VDDecoder *decoder = nullptr; // owned; used by the decode engine's thread only

private:
    void open(bool allowHardware);
    int streamIndex_ = -1;
};

} // namespace tp
