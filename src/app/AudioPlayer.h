#pragma once
// Plays one audio stream in sync with the player's video clock (miniaudio: WASAPI on Windows, PulseAudio / ALSA on Linux, Core Audio on macOS).
//
// The video clock is the master: TPlayer never skips frames, so the sound follows the picture.
// Every output buffer is aligned to the picture's clock as it is being filled: the sample that will
// be heard next is compared with the media time the picture will show by then, a start or a large
// error is corrected exactly (silence inserted or samples dropped) and small drift (the output
// device's clock against the computer's) is steered away by reading up to 0.5 % faster or slower.
// Forward speeds 0.25x - 4x keep their pitch (FFmpeg's atempo).


#include <memory>

#include "AudioDecoder.h"

namespace tp {

class AudioPlayer {
public:
    static constexpr double minRate = 0.25, maxRate = 4;

    explicit AudioPlayer(std::shared_ptr<AudioDecoder> decoder);
    ~AudioPlayer();
    AudioPlayer(const AudioPlayer &) = delete;
    AudioPlayer &operator=(const AudioPlayer &) = delete;

    const AudioStreamInfo &info() const;

    /// Monotonic host time in seconds (the clock the anchors below use).
    static double hostNow();

    /// The picture's clock: stream time = anchorMedia + (host - anchorHost) * rate - delay. A
    /// positive delay plays the sound later. Call whenever the clock changes (play, seek, speed).
    void setClock(double anchorHost, double anchorMedia, double rate, double delay);

    /// Starts the sound at the clock's position. `rate` must be in [minRate, maxRate].
    void start(double rate);
    void stop();
    bool isActive() const;
    void setVolume(float v);
    /// Opens the output ahead of playback (opening a device, Bluetooth in particular, takes time).
    void prewarm();
    /// Releases the output device (after a while without sound).
    void releaseOutput();

    /// Last measured error (sound minus picture, seconds) and the output latency in use.
    double lastError() const;
    double outputLatency() const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

} // namespace tp
