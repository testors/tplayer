#include "Settings.h"

#include <wx/config.h>
#include <wx/fileconf.h>
#include <wx/filename.h>
#include <wx/tokenzr.h>

#include <algorithm>

#include "DecodeEngine.h"
#include "Util.h"

namespace tp {

static bool gTestStore = false;

void Settings::useTestStore(bool test) { gTestStore = test; }

Settings &Settings::shared() {
    static Settings s;
    return s;
}

Settings::Settings() {
    // Not wxConfig::Get(): the store is chosen explicitly so --test runs use their own.
    cfg_ = new wxConfig(gTestStore ? "TPlayer-test" : "TPlayer", "TPlayer");
}

Settings::~Settings() {
    cfg_->Flush();
    delete cfg_;
}

void Settings::flush() { cfg_->Flush(); }

long Settings::readLong(const char *key, long def) const { return cfg_->ReadLong(key, def); }
double Settings::readDouble(const char *key, double def) const { return cfg_->ReadDouble(key, def); }
bool Settings::readBool(const char *key, bool def) const { return cfg_->ReadBool(key, def); }
void Settings::write(const char *key, long v) { cfg_->Write(key, v); }
void Settings::write(const char *key, double v) { cfg_->Write(key, v); }
void Settings::write(const char *key, bool v) { cfg_->Write(key, v); }

int Settings::defaultCacheMB() const { return int(std::clamp<int64_t>(physicalMemoryMB() / 4, 1024, 8192)); }

int Settings::cacheMB() const {
    long v = readLong("cacheMB", 0);
    return v > 0 ? int(v) : defaultCacheMB();
}
void Settings::setCacheMB(int v) { write("cacheMB", long(v)); }

std::vector<int> Settings::cacheChoicesMB() const {
    std::vector<int> out;
    for (int v : {512, 1024, 2048, 4096, 8192, 16384})
        if (v <= physicalMemoryMB() / 2) out.push_back(v);
    if (out.empty()) out.push_back(512);
    return out;
}

int Settings::frameNumberBase() const { return readLong("frameNumberBase", 0) == 1 ? 1 : 0; }
void Settings::setFrameNumberBase(int v) { write("frameNumberBase", long(v == 1 ? 1 : 0)); }
bool Settings::pinOSD() const { return readBool("pinOSD", false); }
void Settings::setPinOSD(bool v) { write("pinOSD", v); }
bool Settings::singleClickTogglesPlay() const { return readBool("singleClickTogglesPlay", true); }
void Settings::setSingleClickTogglesPlay(bool v) { write("singleClickTogglesPlay", v); }
bool Settings::scrollStepsFrames() const { return readBool("scrollStepsFrames", true); }
void Settings::setScrollStepsFrames(bool v) { write("scrollStepsFrames", v); }
double Settings::controlsHideDelay() const { return std::max(0.0, readDouble("controlsHideDelay", 1.5)); }
void Settings::setControlsHideDelay(double v) { write("controlsHideDelay", v); }
const std::vector<double> &Settings::controlsHideChoices() {
    static const std::vector<double> v = {1.5, 2.5, 4, 0};
    return v;
}
bool Settings::oscShowsTime() const { return readBool("oscShowsTime", false); }
void Settings::setOscShowsTime(bool v) { write("oscShowsTime", v); }
bool Settings::oscShowsRemaining() const { return readBool("oscShowsRemaining", false); }
void Settings::setOscShowsRemaining(bool v) { write("oscShowsRemaining", v); }
double Settings::oscOffsetX() const { return readDouble("oscOffsetX", 0); }
double Settings::oscOffsetY() const { return readDouble("oscOffsetY", 0); }
void Settings::setOscOffset(double x, double y) {
    write("oscOffsetX", x);
    write("oscOffsetY", y);
}
bool Settings::playOnOpen() const { return readBool("playOnOpen", true); }
void Settings::setPlayOnOpen(bool v) { write("playOnOpen", v); }
bool Settings::autoLoadSubtitles() const { return readBool("autoLoadSubtitles", true); }
void Settings::setAutoLoadSubtitles(bool v) { write("autoLoadSubtitles", v); }
double Settings::subtitleScale() const {
    double v = readDouble("subtitleScale", 1.0);
    return v > 0 ? std::clamp(v, 0.3, 4.0) : 1;
}
void Settings::setSubtitleScale(double v) { write("subtitleScale", std::clamp(v, 0.3, 4.0)); }
double Settings::volume() const { return std::clamp(readDouble("volume", 1.0), 0.0, 1.0); }
void Settings::setVolume(double v) { write("volume", std::clamp(v, 0.0, 1.0)); }
bool Settings::muted() const { return readBool("muted", false); }
void Settings::setMuted(bool v) { write("muted", v); }

static std::vector<wxString> readList(wxConfigBase *c, const char *key) {
    std::vector<wxString> out;
    wxStringTokenizer t(c->Read(key, wxString()), "\n", wxTOKEN_STRTOK);
    while (t.HasMoreTokens()) out.push_back(t.GetNextToken());
    return out;
}

std::vector<wxString> Settings::recentFiles() const {
    std::vector<wxString> out;
    for (const wxString &p : readList(cfg_, "recentFiles"))
        if (wxFileName::FileExists(p)) out.push_back(p);
    return out;
}

void Settings::addRecentFile(const wxString &path) {
    std::vector<wxString> l = readList(cfg_, "recentFiles");
    l.erase(std::remove(l.begin(), l.end(), path), l.end());
    l.insert(l.begin(), path);
    if (l.size() > 15) l.resize(15);
    wxString s;
    for (const wxString &p : l) s << p << "\n";
    cfg_->Write("recentFiles", s);
    cfg_->Flush();
}

void Settings::clearRecentFiles() {
    cfg_->DeleteEntry("recentFiles");
    cfg_->Flush();
}

EncodeOptions Settings::encodeOptions() const {
    EncodeOptions o;
    auto pick = [&](const char *key, int def, int count) {
        long v = readLong(key, def);
        return int(v >= 0 && v < count ? v : def);
    };
    o.format = EncodeFormat(pick("encode.format", 0, int(EncodeOptions::formatTitles().size())));
    o.encoder = EncodeOptions::Encoder(pick("encode.encoder", 0, 2));
    o.quality = EncodeOptions::Quality(pick("encode.quality", 1, 4));
    o.keyframes = EncodeOptions::Keyframes(pick("encode.keyframes", 0, 3));
    o.audio = EncodeOptions::Audio(pick("encode.audio", 0, 3));
    long r = readLong("encode.resolution", 0);
    const auto &rs = EncodeOptions::resolutions();
    o.resolution = std::find(rs.begin(), rs.end(), int(r)) != rs.end() ? int(r) : 0;
    o.noUpscale = readBool("encode.noUpscale", true);
    o.includeSubfolders = readBool("encode.subfolders", true);
    return o;
}

void Settings::setEncodeOptions(const EncodeOptions &o) {
    write("encode.format", long(o.format));
    write("encode.encoder", long(o.encoder));
    write("encode.quality", long(o.quality));
    write("encode.keyframes", long(o.keyframes));
    write("encode.audio", long(o.audio));
    write("encode.resolution", long(o.resolution));
    write("encode.noUpscale", o.noUpscale);
    write("encode.subfolders", o.includeSubfolders);
    cfg_->Flush();
}

const std::vector<double> &Settings::speeds() {
    static const std::vector<double> v = {0.1, 0.25, 0.5, 1, 2, 4, 8};
    return v;
}

const std::vector<double> &Settings::subtitleScaleChoices() {
    static const std::vector<double> v = {0.75, 1, 1.25, 1.5, 2};
    return v;
}

int Settings::addListener(std::function<void()> f) {
    int id = nextListener_++;
    listeners_.emplace_back(id, std::move(f));
    return id;
}

void Settings::removeListener(int id) {
    listeners_.erase(std::remove_if(listeners_.begin(), listeners_.end(), [id](const auto &p) { return p.first == id; }),
                     listeners_.end());
}

void Settings::notifyChanged() {
    cfg_->Flush();
    auto copy = listeners_; // a listener may remove itself
    for (auto &[id, f] : copy) f();
}

// MARK: Cache budget

CacheBudget &CacheBudget::shared() {
    static CacheBudget c;
    return c;
}

void CacheBudget::add(DecodeEngine *e) {
    engines_.push_back(e);
    apply();
}

void CacheBudget::remove(DecodeEngine *e) {
    engines_.erase(std::remove(engines_.begin(), engines_.end(), e), engines_.end());
    apply();
}

void CacheBudget::setPressureFactor(double f) {
    if (f == pressure_) return;
    pressure_ = f;
    apply();
}

void CacheBudget::apply() {
    if (engines_.empty()) return;
    double total = double(Settings::shared().cacheMB()) * 1048576.0 * pressure_;
    auto each = int64_t(total / double(engines_.size()));
    for (auto *e : engines_) e->setBudgetBytes(each);
}

} // namespace tp
