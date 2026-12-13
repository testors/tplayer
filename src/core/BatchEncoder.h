#pragma once
// Batch video encoding with the ffmpeg command line tool (bundled with TPlayer, or one on PATH).
// Every frame is kept with its original timestamp (-fps_mode passthrough), so frame N of the output
// is frame N in TPlayer. Results go to a hidden staging folder and are then moved to a free name in
// the output folder: originals and earlier results are never overwritten.

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tp {

class Process;

enum class EncodeFormat { H264, HEVC, AV1, ProRes, PNG };

struct EncodeOptions {
    enum class Encoder { Software, Hardware };
    enum class Quality { Lossless, High, Standard, Small };
    enum class Keyframes { Auto, Second, EveryFrame };
    enum class Audio { AAC, Copy, None };

    EncodeFormat format = EncodeFormat::H264;
    Encoder encoder = Encoder::Software;
    Quality quality = Quality::High;
    Keyframes keyframes = Keyframes::Auto;
    int resolution = 0; // 0 = original, else output height
    bool noUpscale = true;
    Audio audio = Audio::AAC;
    bool includeSubfolders = true;

    static const std::vector<std::string> &formatTitles();
    static const std::vector<std::string> &encoderTitles();
    static const std::vector<std::string> &qualityTitles();
    static const std::vector<std::string> &keyframeTitles();
    static const std::vector<std::string> &audioTitles();
    /// Output heights offered (0 = original) and their titles.
    static const std::vector<int> &resolutions();
    static std::string resolutionTitle(int r);

    static std::string formatHint(EncodeFormat f);
    static std::string fileExtension(EncodeFormat f);
    static bool hasEncoderChoice(EncodeFormat f);
    static bool hasQuality(EncodeFormat f);
    static bool hasKeyframes(EncodeFormat f) { return hasQuality(f); }
    static bool hasAudio(EncodeFormat f) { return f != EncodeFormat::PNG; }
    /// The platform's hardware encoders (VideoToolbox, Media Foundation), if any.
    static bool hardwareAvailable();
    /// Tooltip of the encoder choice ("Hardware uses ...").
    static std::string hardwareDescription();

    /// ffmpeg arguments after the input. `output` is a file, or for PNG the sequence pattern.
    std::vector<std::string> ffmpegArguments(const std::string &output, int frameBase) const;
};

struct EncodeReport {
    int written = 0;
    std::vector<std::string> errors;
    bool cancelled = false;
    std::vector<std::string> outputs;
};

namespace BatchEncoder {
bool isVideo(const std::string &path);
/// ffmpeg next to the executable (bundled builds), else Homebrew's (macOS) or one on PATH. Empty if none.
std::string ffmpegPath();
/// Video files in the selection (folders scanned; the output folder, hidden files, packages and
/// symlinked folders skipped), sorted by path.
std::vector<std::string> inputs(const std::vector<std::string> &selection, const std::string &output, bool recursive,
                                std::vector<std::string> &errors);
/// Moves `item` to `dst`, or "name (2).ext", "name (3).ext", ... without ever replacing anything.
/// Returns the final path, or an empty string (and sets `error`).
std::string moveToAvailable(const std::string &item, const std::string &dst, std::string *error);
} // namespace BatchEncoder

/// One batch run on a background thread. Callbacks are called on that thread.
class BatchEncodeJob {
public:
    struct Progress {
        int index = 0, count = 0;
        std::string name;
        double fraction = -1; // of the current file, -1 when unknown
        std::string speed;    // ffmpeg's "2.3x"
    };

    BatchEncodeJob(std::vector<std::string> selection, std::string output, EncodeOptions options, std::string ffmpeg,
                   int frameBase);
    ~BatchEncodeJob();
    BatchEncodeJob(const BatchEncodeJob &) = delete;
    BatchEncodeJob &operator=(const BatchEncodeJob &) = delete;

    std::function<void(const Progress &)> onProgress;
    std::function<void(const EncodeReport &)> onFinish;

    void start();
    void cancel();
    bool isCancelled() const { return cancelled_.load(); }
    bool isRunning() const { return running_.load(); }
    /// Blocks until the job has stopped (after cancel), at most `seconds`.
    void waitUntilStopped(double seconds);

private:
    EncodeReport run();
    bool encode(const std::string &input, const std::string &target, int index, int count, std::string *error);

    std::vector<std::string> selection_;
    std::string output_;
    EncodeOptions options_;
    std::string ffmpeg_;
    int frameBase_;
    std::atomic<bool> cancelled_{false};
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex processLock_;
    Process *process_ = nullptr;
};

} // namespace tp
