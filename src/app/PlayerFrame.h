#pragma once
// One player window, laid out like IINA: the video fills the window, a floating controller fades in on
// mouse movement, an OSD reports position changes, and a sidebar slides in from the right with frame /
// pixel / file details.

#include <wx/frame.h>
#include <wx/longlong.h>
#include <wx/timer.h>

#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include "AudioDecoder.h"
#include "Background.h"
#include "DecodeEngine.h"
#include "Frame.h"
#include "Overlays.h"
#include "Subtitles.h"
#include "VideoSource.h"

class wxMenu;

namespace tp {

class AudioPlayer;
class InfoSidebar;
class VideoCanvas;
struct KeySpec;

class PlayerFrame : public wxFrame {
public:
    explicit PlayerFrame(const wxString &path);
    ~PlayerFrame() override;

    wxString path() const { return path_; }
    bool isLoaded() const { return engine_ != nullptr; }
    bool hasAudio() const { return audio_ != nullptr; }
    void loadSubtitleFile(const wxString &file);

    // Commands (menus and keys)
    void playPause();
    void playForward();
    void playBackward();
    void pausePlayback();
    void step(int n, bool isRepeat);
    void stepToChange(int dir, bool isRepeat);
    void goKeyframe(int dir, bool isRepeat = false);
    void seekSeconds(double s, bool isRepeat);
    void firstFrame();
    void lastFrame();
    void goToFrame();
    void speedUp();
    void speedDown();
    void doubleSpeed();
    void halfSpeed();
    void normalSpeed() { changeSpeed(1); }
    void toggleFullScreen();
    void toggleFloatOnTop();
    void resizeWindow(std::optional<double> videoScale);
    void applyZoom(int z);
    void zoomIn();
    void zoomOut();
    void exportFrame();
    void copyFrameImage();
    void copyFrameInfo();
    /// Cut / Copy / Paste / Select All when no text field has the focus.
    void editCommand(int id);
    void toggleSidebar();
    void togglePinOSD();
    void toggleMute();
    void volumeUp();
    void volumeDown();
    void audioDelayUp();
    void audioDelayDown();
    void audioDelayReset();
    void toggleSubtitles();
    void nextSubtitleTrack();
    void loadSubtitles();
    void nextSubtitleLine() { subtitleStep(1); }
    void previousSubtitleLine() { subtitleStep(-1); }
    void subtitleDelayUp();
    void subtitleDelayDown();
    void subtitleDelayReset();
    void subtitleLarger();
    void subtitleSmaller();
    void subtitleSizeReset();

    /// Test / automation: runs commands once the video is loaded (see App: --script).
    ///   wait SECONDS | key KEYS [COUNT] | action MENU-ITEM | controls | shot FILE.png | state FILE |
    ///   sidebar FILE | shortcuts FILE | quit
    void runScript(std::vector<wxString> lines);

private:
    struct ChangeSearch {
        int dir;
        std::optional<FrameSignature> reference;
        int origin;
        int next;
        double started;
    };
    struct SubtitleOption {
        std::shared_ptr<SubtitleSource> source;
        SubtitleStream stream;
    };

    const MediaIndex *index() const { return source_ ? source_->index.get() : nullptr; }
    int base() const;
    int clampFrame(int i) const;

    // Building
    void buildViews();
    void layoutOverlays();
    void updateMenuState();
    void fillAudioTrackMenu(wxMenu *m);
    void fillSubtitleTrackMenu(wxMenu *m);
    void onMenu(wxCommandEvent &e);
    void onMenuOpen(wxMenuEvent &e);

    // Overlays
    void showOsd(const wxString &text, const wxString &sub = wxString(), double progress = -1, double duration = 1.4);
    void setOsdPinned(bool p);
    void showCenterBox(const wxString &text, bool busy);
    void hideCenterBox();
    bool overlayMouse(wxMouseEvent &e, double x, double y);
    void oscAction(OscOverlay::Part p);
    void showSpeedMenu();
    void setUpAccessibility();
    void scrub(int frame, bool done);
    /// `x`: the pointer (canvas DIP), for the seek bar.
    void setOscHover(OscOverlay::Part p, double x = 0);

    // Controls visibility
    void mouseActivity();
    void mouseLeftWindow();
    void mouseCaptureLost();
    void restartHideTimer();
    void autoHide();
    void setControlsVisible(bool v);
    void moveOsc(double dx, double dy);
    void updateSeekTip(int frame);
    void syncTitlebar();

    // Loading. The video shows and plays as soon as the start of the file is indexed; the index grows
    // while the rest is scanned in the background.
    void startLoading();
    void didLoad(std::shared_ptr<VideoSource> src, std::shared_ptr<const MediaIndex> index,
                 std::vector<AudioStreamInfo> streams, int audioSel, std::shared_ptr<AudioDecoder> decoder);
    void indexGrew(std::shared_ptr<const MediaIndex> index);
    void indexDone(VideoSource::ScanResult result);
    void indexProgressed(double fraction);
    void loadFailed(const wxString &message);
    /// While indexing: frame i (or time t) is not indexed yet, so it cannot be shown. Tells the user so.
    bool notIndexedYet(int i);
    bool notIndexedYet(double t);
    void showIndexingNotice();
    wxString indexingText() const;
    /// While indexing: the share (0...1) of the whole file's length that is indexed, by the length the
    /// file's header tells.
    double indexedShare() const;
    void sizeWindowToVideo();
    void updateAspectLock();

    // Navigation / display
    void go(int i, int direction, bool announce = true);
    std::optional<int> parseTarget(const wxString &text) const;
    void jump(const wxString &text);
    void engineUpdated();
    void refreshDisplay();
    void showFrame(const FramePtr &f);
    void showUndecodable(int i);
    void scheduleWaitingIndicator();
    void cancelWaitingIndicator();
    void continueChangeSearch();
    void finishChangeSearch(int i, const ChangeSearch &s);
    wxString pictureText(int i, const FramePtr &f);
    void closeJumpPanel();
    void jumpKey(wxKeyEvent &e);
    void announceWindowSize(std::optional<double> scale);

    // Playback
    void play(double r);
    void pause();
    void setRate(double r);
    void changeSpeed(double s);
    void tick();

    // Information
    wxString typeText(const FramePtr &f, bool key) const;
    void announceFrame(int i, const FramePtr &f);
    void updateOscLabels(int i);
    void updateFrameInfo(int i, const FramePtr &f);
    void updatePixelInfo();
    void updateZoomInfo();
    void announceZoom();
    void fillFileInfo();
    void updateStatus();
    void settingsChanged();
    wxString frameInfoText() const;

    // Keyboard
    void onCharHook(wxKeyEvent &e);
    bool isAutoRepeat(const wxKeyEvent &e);
    int lastKeyCode_ = 0;
    bool handlingKey_ = false; // a command runs from a key, not a menu
    wxLongLong lastKeyTime_ = 0;
    bool handleKey(const KeySpec &k, bool repeat);
    bool isEditingText() const;

    // Audio
    void attachAudio(std::shared_ptr<AudioDecoder> decoder);
    void syncAudio();
    void pushAudioClock();
    void applyVolume();
    void updateVolumeUI();
    void setVolume(double v, bool announce);
    wxString audioTitle(const AudioStreamInfo &s) const;
    void selectAudioTrack(int i);
    void changeAudioDelay(double d);
    void updateAudioDelayInfo();

    // Subtitles
    std::vector<SubtitleOption> subtitleOptions() const;
    void setUpSubtitles();
    bool matchesPreferredLanguage(const SubtitleOption &o) const;
    void selectDefaultSubtitle();
    wxString subtitleTitle(const SubtitleOption &o) const;
    void selectSubtitle(int i, bool announce = true);
    void updateSubtitle();
    void updateSubtitleInfo();
    void updateSubtitleCue();
    void changeSubtitleDelay(double d);
    void subtitleStep(int dir);
    void changeSubtitleScale(double v);

    // Window
    void onClose(wxCloseEvent &e);
    void onFullScreenChanged();
    void animateSidebar();
    void teardown();
    /// Runs `work` on a background thread, then `done` with its result here (if the window still exists).
    template <class R>
    void background(std::function<R()> work, std::function<void(R)> done);
#if defined(__WXMSW__)
    WXLRESULT MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) override;
#endif

    wxString path_;
    std::shared_ptr<VideoSource> source_;
    std::unique_ptr<DecodeEngine> engine_;
    std::shared_ptr<std::atomic<bool>> closing_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<int> alive_ = std::make_shared<int>(1);

    // Views
    wxWindow *root_ = nullptr;
    std::unique_ptr<VideoCanvas> canvas_; // deleted first, while its widget still exists
    InfoSidebar *sidebar_ = nullptr;
    wxWindow *sideHolder_ = nullptr; // clips the sidebar while it slides
    OscOverlay osc_;
    OsdOverlay osd_;
    InfoBoxOverlay centerBox_, loadingBox_;
    SeekTipOverlay seekTip_;
    SeekTipOverlay notice_; // small balloon above the controller ("Indexing frames… 42%")
    wxTimer noticeTimer_;
    wxTimer loadingTimer_; // the loading box only shows when the start of the file takes a while
    JumpOverlay jump_;
    ShadeOverlay shade_;
    double oscOffsetX_ = 0, oscOffsetY_ = 0; // y up
    static constexpr double kOscMargin = 28;
    bool osdPinned_ = false;
    wxTimer osdHideTimer_;
    wxTimer sizeOsdTimer_; // the zoom % after a window size change settles
    std::optional<double> sizeOsdScale_;

    // Controller interaction
    OscOverlay::Part oscPressed_ = OscOverlay::Part::None;
    bool oscDragging_ = false, oscDragMoved_ = false;
    double oscDragLastX_ = 0, oscDragLastY_ = 0;
    wxString tooltip_;

    // Jump panel
    bool jumpOpen_ = false;
    wxTimer caretTimer_;

    // Sidebar
    bool sidebarVisible_ = false;
    double sidebarShown_ = 0; // 0 hidden ... 1 shown
    double sidebarAnimFrom_ = 0, sidebarAnimStart_ = 0;
    wxTimer sidebarTimer_;

    // State
    bool indexing_ = false; // the index is partial: the rest of the file is being scanned
    double indexProgress_ = 0;
    double seekHoverX_ = 0; // pointer over the seek bar (canvas DIP)
    int focus_ = 0;
    std::optional<int> displayed_;
    FramePtr currentFrame_;
    int direction_ = 1;
    bool playing_ = false;
    double rate_ = 1;
    double speed_ = 1;
    Ticker ticker_;
    double anchorHost_ = 0;
    double anchorMedia_ = 0;
    wxTimer waitTimer_;
    wxTimer spinTimer_;
    wxTimer statusTimer_;
    std::optional<wxPoint> pointerPixel_;
    bool controlsVisible_ = true;
    wxTimer hideTimer_;
    wxTimer singleClickTimer_;
    bool announceNext_ = false;
    int playOrigin_ = 0;
    std::optional<double> scrubResumeRate_;
    std::optional<ChangeSearch> changeSearch_;
    wxString announceNote_;
    bool cursorHidden_ = false;
    wxStockCursor pointerShape_ = wxCURSOR_NONE; // hand over the controller labels, I-beam over the jump field
    void setPointerShape(wxStockCursor shape);
    bool jumpSelecting_ = false; // dragging a selection in the jump field
    bool lastFullScreen_ = false;
    int settingsListener_ = 0;
    std::vector<wxString> script_;
    wxTimer scriptTimer_;
    double aspectW_ = 0, aspectH_ = 0;

    // Audio
    std::unique_ptr<AudioPlayer> audio_;
    std::vector<AudioStreamInfo> audioStreams_;
    int audioSelection_ = -1;
    int audioGeneration_ = 0;
    bool audioHolding_ = false;
    double audioDelay_ = 0;
    wxTimer audioIdleTimer_;

    // Subtitles
    std::vector<std::shared_ptr<SubtitleSource>> subtitleSources_;
    std::shared_ptr<SubtitleTrack> subtitleTrack_;
    int subtitleSelection_ = -1;
    /// The user picked a track (or Off): automatic choices no longer change the selection.
    bool subtitleChosen_ = false;
    int subtitleGeneration_ = 0;
    bool subtitlesVisible_ = true;
    double subtitleDelay_ = 0;
    double subtitleOrigin_ = 0;
};

} // namespace tp
