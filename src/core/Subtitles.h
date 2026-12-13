#pragma once
// Subtitle sources (embedded or external files) and decoded tracks.

#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "vdecoder.h"

namespace tp {

class VideoSource;
class MediaIndex;

struct SubtitleStream {
    int position = 0;    // in its source
    int streamIndex = 0; // in its file
    bool isBitmap = false;
    bool isDefault = false;
    bool isForced = false;
    bool isHearingImpaired = false;
    std::string codec;
    std::string language;
    std::string title;
    int64_t packetCount = 0;
};

class SubtitleError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// The subtitle streams of one file: the video itself (collected while indexing it) or an external
/// subtitle file.
class SubtitleSource {
public:
    SubtitleSource(VDSubSource *handle, const std::string &file);
    ~SubtitleSource();
    SubtitleSource(const SubtitleSource &) = delete;
    SubtitleSource &operator=(const SubtitleSource &) = delete;

    VDSubSource *handle;
    /// Empty when the subtitles are embedded in the video.
    std::string file;
    std::vector<SubtitleStream> streams;

    /// Extensions of subtitle files TPlayer can load.
    static const std::vector<std::string> &fileExtensions();
    static bool isSubtitleFile(const std::string &path);
    /// Loads an external subtitle file (converted to UTF-8 first when it uses another encoding).
    /// Throws SubtitleError.
    static std::shared_ptr<SubtitleSource> load(const std::string &path);
    /// Subtitle files that belong to a video, IINA style: in the same folder (or a Subs / Subtitles
    /// folder next to it) with a name that starts with the video's name ("movie.srt", "movie.ko.smi").
    /// Files in Subs/<video name>/ always match; other files directly in Subs/ only when the video is
    /// alone in its folder (a movie release, not a season of episodes).
    static std::vector<std::string> matchingFiles(const std::string &videoPath);
    /// Text of a subtitle file that is not UTF-8, converted to UTF-8 (nullopt if it already is).
    static std::optional<std::string> decodeText(const std::string &data);
    /// Video time (absolute pts seconds) that is time zero for these subtitles: embedded streams share
    /// the video's timeline; external files start at the container start, like mpv.
    double timeOrigin(const VideoSource &video) const;
};

/// One decoded subtitle stream, ready to render. Create anywhere, then use from one thread at a time.
class SubtitleTrack {
public:
    /// Throws SubtitleError.
    SubtitleTrack(std::shared_ptr<SubtitleSource> source, const SubtitleStream &stream, int videoWidth, int videoHeight);
    ~SubtitleTrack();
    SubtitleTrack(const SubtitleTrack &) = delete;
    SubtitleTrack &operator=(const SubtitleTrack &) = delete;

    std::shared_ptr<SubtitleSource> source;
    SubtitleStream stream;
    int eventCount = 0;

    struct Rendered {
        enum Kind { Unchanged, Empty, Image } kind = Unchanged;
        int x = 0, y = 0, w = 0, h = 0;  // canvas pixels, origin top-left
        std::shared_ptr<uint8_t> pixels; // premultiplied BGRA, stride w * 4
    };
    Rendered render(int64_t timeMs, int width, int height, double fontScale);
    /// Makes the next render report a change (e.g. after the picture was cleared elsewhere).
    void invalidate();

    struct Cue {
        int64_t startMs, endMs;
        std::string text;
        int count;
    };
    std::optional<Cue> cue(int64_t timeMs) const;
    /// Start of the next (direction > 0) or previous cue.
    std::optional<int64_t> step(int64_t timeMs, int direction) const;

private:
    VDSubTrack *handle_;
};

} // namespace tp
