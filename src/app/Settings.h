#pragma once
// User settings (wxConfig: the registry on Windows, ~/Library/Preferences on macOS, ~/.config on
// Linux) and the frame cache budget shared by open players.

#include <wx/string.h>

#include <functional>
#include <vector>

#include "BatchEncoder.h"

class wxConfigBase;

namespace tp {

class DecodeEngine;

class Settings {
public:
    static Settings &shared();
    /// --test: a separate settings store, so tests never touch the user's.
    static void useTestStore(bool test);

    int defaultCacheMB() const;
    int cacheMB() const;
    void setCacheMB(int v);
    std::vector<int> cacheChoicesMB() const;

    int frameNumberBase() const;
    void setFrameNumberBase(int v);
    bool pinOSD() const;
    void setPinOSD(bool v);
    bool singleClickTogglesPlay() const;
    void setSingleClickTogglesPlay(bool v);
    bool scrollStepsFrames() const;
    void setScrollStepsFrames(bool v);
    /// Seconds of mouse inactivity before the controls fade out (0 = never).
    double controlsHideDelay() const;
    void setControlsHideDelay(double v);
    static const std::vector<double> &controlsHideChoices();
    bool oscShowsTime() const;
    void setOscShowsTime(bool v);
    bool oscShowsRemaining() const;
    void setOscShowsRemaining(bool v);
    double oscOffsetX() const;
    double oscOffsetY() const;
    void setOscOffset(double x, double y);
    /// Start playing as soon as a file is opened (IINA).
    bool playOnOpen() const;
    void setPlayOnOpen(bool v);
    bool autoLoadSubtitles() const;
    void setAutoLoadSubtitles(bool v);
    double subtitleScale() const;
    void setSubtitleScale(double v);
    double volume() const;
    void setVolume(double v);
    bool muted() const;
    void setMuted(bool v);
    /// Existing files only, most recent first.
    std::vector<wxString> recentFiles() const;
    void addRecentFile(const wxString &path);
    void clearRecentFiles();

    EncodeOptions encodeOptions() const;
    void setEncodeOptions(const EncodeOptions &o);

    static const std::vector<double> &speeds();
    static const std::vector<double> &subtitleScaleChoices();

    /// Open windows pick up changes through these listeners (called on the UI thread).
    int addListener(std::function<void()> f);
    void removeListener(int id);
    void notifyChanged();

    void flush();

private:
    Settings();
    ~Settings();
    long readLong(const char *key, long def) const;
    double readDouble(const char *key, double def) const;
    bool readBool(const char *key, bool def) const;
    void write(const char *key, long v);
    void write(const char *key, double v);
    void write(const char *key, bool v);

    wxConfigBase *cfg_;
    std::vector<std::pair<int, std::function<void()>>> listeners_;
    int nextListener_ = 1;
};

/// Splits the global cache budget between open players; shrinks it while the system is short of
/// memory (memory pressure: warning = half, critical = a quarter).
class CacheBudget {
public:
    static CacheBudget &shared();
    void add(DecodeEngine *e);
    void remove(DecodeEngine *e);
    void apply();
    /// 1, 0.5 or 0.25.
    void setPressureFactor(double f);

private:
    std::vector<DecodeEngine *> engines_;
    double pressure_ = 1;
};

} // namespace tp
