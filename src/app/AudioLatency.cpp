#include "AudioLatency.h"

#if defined(__APPLE__)
#include <CoreAudio/CoreAudio.h>

#include <algorithm>

namespace tp {

namespace {
template <class T>
bool get(AudioObjectID obj, AudioObjectPropertySelector sel, AudioObjectPropertyScope scope, T &out) {
    AudioObjectPropertyAddress a{sel, scope, kAudioObjectPropertyElementMain};
    UInt32 size = sizeof(T);
    return AudioObjectGetPropertyData(obj, &a, 0, nullptr, &size, &out) == noErr;
}
} // namespace

double platformOutputLatency() {
    // The same total AVAudioEngine reports as presentationLatency.
    AudioObjectID dev = kAudioObjectUnknown;
    if (!get(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultOutputDevice, kAudioObjectPropertyScopeGlobal, dev) ||
        dev == kAudioObjectUnknown)
        return -1;
    Float64 rate = 0;
    if (!get(dev, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, rate) || rate <= 0) return -1;
    UInt32 latency = 0, safety = 0, buffer = 0, stream = 0;
    get(dev, kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, latency);
    get(dev, kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput, safety);
    get(dev, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeOutput, buffer);
    // Latency of the first output stream.
    AudioObjectPropertyAddress sa{kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(dev, &sa, 0, nullptr, &size) == noErr && size >= sizeof(AudioStreamID)) {
        AudioStreamID streams[16];
        size = std::min<UInt32>(size, sizeof streams);
        if (AudioObjectGetPropertyData(dev, &sa, 0, nullptr, &size, streams) == noErr)
            get(streams[0], kAudioStreamPropertyLatency, kAudioObjectPropertyScopeGlobal, stream);
    }
    return double(latency + safety + buffer + stream) / rate;
}

} // namespace tp

#else

namespace tp {
double platformOutputLatency() { return -1; }
} // namespace tp

#endif
