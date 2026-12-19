#include "PlayerFrame.h"

#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/display.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/menu.h>
#include <wx/modalhook.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>
#include <wx/time.h>
#include <wx/utils.h>
#include <wx/wfstream.h>

#if defined(__WXMSW__)
#include <wx/msw/wrapwin.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <set>
#include <thread>

#include "App.h"
#include "AudioPlayer.h"
#include "Background.h"
#include "Commands.h"
#include "FrameExport.h"
#include "Platform.h"
#include "Settings.h"
#include "Sidebar.h"
#include "Util.h"
#include "VideoCanvas.h"
#include "AppWindows.h"
#include "WxText.h"

namespace tp {

namespace {
constexpr double kAudioDelayStep = 0.1;
constexpr double kSubtitleDelayStep = 0.2;

double now() { return AudioPlayer::hostNow(); }

wxString ordinalFrame(int n) {
    const char *suffix = "th";
    if (n % 10 == 1 && n % 100 != 11) suffix = "st";
    else if (n % 10 == 2 && n % 100 != 12) suffix = "nd";
    else if (n % 10 == 3 && n % 100 != 13) suffix = "rd";
    return wxString::Format("%d%s frame", n, suffix);
}

wxString codecLabel(const std::string &c) {
    if (c == "subrip" || c == "srt") return "SRT";
    if (c == "ass") return "ASS";
    if (c == "ssa") return "SSA";
    if (c == "webvtt") return "WebVTT";
    if (c == "mov_text") return "TX3G";
    if (c == "sami") return "SAMI";
    if (c == "hdmv_pgs_subtitle") return "PGS";
    if (c == "dvd_subtitle") return "VobSub";
    if (c == "dvb_subtitle") return "DVB";
    return W(c).Upper();
}

/// Files dropped on the player: subtitle files are loaded into it, videos open in their own window.
class DropTarget : public wxFileDropTarget {
public:
    explicit DropTarget(PlayerFrame *f) : frame_(f) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString &files) override {
        std::vector<wxString> others;
        for (const wxString &f : files) {
            if (SubtitleSource::isSubtitleFile(U(f))) frame_->loadSubtitleFile(f);
            else others.push_back(f);
        }
        for (const wxString &f : others) App::get().openFile(f);
        return true;
    }

private:
    PlayerFrame *frame_;
};

void setClipboardText(const wxString &s) {
    if (wxTheClipboard->Open()) {
        wxTheClipboard->SetData(new wxTextDataObject(s));
        wxTheClipboard->Close();
    }
}

wxString clipboardText() {
    wxString s;
    if (wxTheClipboard->Open()) {
        if (wxTheClipboard->IsSupported(wxDF_UNICODETEXT) || wxTheClipboard->IsSupported(wxDF_TEXT)) {
            wxTextDataObject d;
            if (wxTheClipboard->GetData(d)) s = d.GetText();
        }
        wxTheClipboard->Close();
    }
    return s;
}
} // namespace

template <class R>
void PlayerFrame::background(std::function<R()> work, std::function<void(R)> done) {
    std::weak_ptr<int> alive = alive_;
    runInBackground([work = std::move(work), done = std::move(done), alive]() mutable {
        auto r = std::make_shared<R>(work());
        postToUI([done = std::move(done), r, alive] {
            if (alive.lock()) done(std::move(*r));
        });
    });
}

PlayerFrame::PlayerFrame(const wxString &path)
    : wxFrame(nullptr, wxID_ANY, fileNameOf(path), wxDefaultPosition, wxSize(960, 540),
              wxDEFAULT_FRAME_STYLE | wxWANTS_CHARS),
      path_(path) {
    SetBackgroundColour(*wxBLACK);
    SetRepresentedFilename(path);
    SetIcons(appIcons()); // title bar / taskbar (Windows, Linux)
    platform::setUpPlayerWindow(this);
#if defined(__WXOSX__)
    EnableFullScreenView(true);
#endif
    SetMenuBar(commands::buildMenuBar(true));
    Bind(wxEVT_MENU, &PlayerFrame::onMenu, this);
    Bind(wxEVT_MENU_OPEN, &PlayerFrame::onMenuOpen, this);
    Bind(wxEVT_CHAR_HOOK, &PlayerFrame::onCharHook, this);
    // Focus moving in or out of a text field enables / disables Cut, Paste and Select All.
    Bind(wxEVT_CHILD_FOCUS, [this](wxChildFocusEvent &e) {
        e.Skip();
        CallAfter([this] { updateMenuState(); });
    });
#if !defined(__WXOSX__) && wxCHECK_VERSION(3, 3, 0)
    // Single keys listed in the menus are handled by onCharHook (with key repeat) instead of acting as
    // accelerators; Ctrl shortcuts stay accelerators (text fields may claim them first). wxGTK 3.2 gives
    // keys to the focused window before the menu accelerators anyway.
    Bind(wxEVT_ACCELERATOR_KEY, [](wxAcceleratorKeyEvent &e) {
        if (commands::fromEvent(e).mods & wxMOD_CONTROL) e.Skip();
    });
#endif
    Bind(wxEVT_CLOSE_WINDOW, &PlayerFrame::onClose, this);
    Bind(wxEVT_FULLSCREEN, [this](wxFullScreenEvent &e) {
        e.Skip();
        CallAfter([this] { onFullScreenChanged(); });
    });
    Bind(wxEVT_SIZE, [this](wxSizeEvent &e) {
        e.Skip();
        if (IsFullScreen() != lastFullScreen_) CallAfter([this] { onFullScreenChanged(); });
    });
    Bind(wxEVT_ACTIVATE, [this](wxActivateEvent &e) {
        e.Skip();
        if (!e.GetActive()) {
            seekTip_.setOpacity(0);
            if (canvas_) canvas_->refresh();
        } else {
            // This window's menu bar is installed now: its Window menu lists the windows.
            postToUI([] { platform::updateWindowsMenu(); });
        }
    });

    waitTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        if (displayed_ == focus_ || playing_) return;
        canvas_->setDimmed(true);
        showCenterBox(wxString::Format(utf8("Decoding frame %d…"), focus_ + base()), true);
    });
    spinTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        centerBox_.spin = (centerBox_.spin + 1) % 12; // the painter expects 0...11
        centerBox_.setNeedsRender();
        canvas_->refresh();
    });
    statusTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) { updateStatus(); });
    hideTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) { autoHide(); });
    singleClickTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) { playPause(); });
    audioIdleTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        if (audio_) audio_->releaseOutput();
    });
    osdHideTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        osd_.fadeTo(0, 0.3);
        canvas_->overlaysChanged();
    });
    caretTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        jump_.caretOn = !jump_.caretOn;
        jump_.setNeedsRender();
        canvas_->refresh();
    });
    sizeOsdTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        int pct = int(std::lround(canvas_->effectiveScale() * 100));
        const std::optional<double> &scale = sizeOsdScale_;
        if (scale && *scale == 0.5) showOsd(wxString::Format("Half Size (%d%%)", pct));
        else if (scale && *scale == 1) showOsd(wxString::Format("Normal Size (%d%%)", pct));
        else if (scale && *scale == 2) showOsd(wxString::Format("Double Size (%d%%)", pct));
        else showOsd(wxString::Format("Fit to Screen (%d%%)", pct));
    });
    sidebarTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) { animateSidebar(); });
    noticeTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        notice_.fadeTo(0, 0.3);
        canvas_->overlaysChanged();
    });
    loadingTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) {
        if (engine_) return;
        loadingBox_.setOpacity(1);
        canvas_->overlaysChanged();
    });
    scriptTimer_.Bind(wxEVT_TIMER, [this](wxTimerEvent &) { runScript(script_); });

    buildViews();
    settingsListener_ = Settings::shared().addListener([this] { settingsChanged(); });
    SetMinClientSize(FromDIP(wxSize(320, 180)));
    Centre();
    startLoading();
}

PlayerFrame::~PlayerFrame() {
    teardown();
    // Its timers and callbacks point into this window, and it owns the GL context and the last frame.
    canvas_.reset();
}

int PlayerFrame::base() const { return Settings::shared().frameNumberBase(); }

int PlayerFrame::clampFrame(int i) const {
    const MediaIndex *idx = index();
    return std::clamp(i, 0, (idx ? idx->count() : 1) - 1);
}

// MARK: Building

void PlayerFrame::buildViews() {
    root_ = new wxWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS | wxBORDER_NONE);
    root_->SetBackgroundColour(*wxBLACK);
    canvas_ = std::make_unique<VideoCanvas>(root_);
    sideHolder_ = new wxWindow(root_, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE);
    sideHolder_->SetBackgroundColour(wxColour(30, 30, 32));
    sidebar_ = new InfoSidebar(sideHolder_);
    sideHolder_->Bind(wxEVT_SIZE, [this](wxSizeEvent &e) {
        sidebar_->SetSize(0, 0, sidebar_->FromDIP(InfoSidebar::kWidth), sideHolder_->GetClientSize().y);
        e.Skip();
    });
    sideHolder_->SetMinSize(wxSize(0, -1));
    sideHolder_->Hide();
    auto *row = new wxBoxSizer(wxHORIZONTAL);
    row->Add(canvas_->widget(), 1, wxEXPAND);
    row->Add(sideHolder_, 0, wxEXPAND);
    root_->SetSizer(row);
    auto *outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(root_, 1, wxEXPAND);
    SetSizer(outer);
    canvas_->widget()->SetDropTarget(new DropTarget(this));
    sideHolder_->SetDropTarget(new DropTarget(this));

    canvas_->setOverlays({&shade_, &osd_, &centerBox_, &loadingBox_, &osc_, &seekTip_, &notice_, &jump_});
    setUpAccessibility();
    canvas_->overlayMouse = [this](wxMouseEvent &e, double x, double y) { return overlayMouse(e, x, y); };
    canvas_->onMouseActivity = [this] { mouseActivity(); };
    canvas_->onMouseLeft = [this] { mouseLeftWindow(); };
    canvas_->onCaptureLost = [this] { mouseCaptureLost(); };
    canvas_->onPointer = [this](std::optional<wxPoint> p) {
        pointerPixel_ = p;
        updatePixelInfo();
    };
    canvas_->onZoomChanged = [this] { updateZoomInfo(); };
    canvas_->onCanvasChanged = [this] { updateSubtitle(); };
    canvas_->onSingleClick = [this] {
        if (!Settings::shared().singleClickTogglesPlay() || !engine_) return;
        singleClickTimer_.StartOnce(int(platform::doubleClickInterval() * 1000));
    };
    canvas_->onDoubleClick = [this] {
        singleClickTimer_.Stop();
        toggleFullScreen();
    };
    canvas_->onScrollStep = [this](int n) {
        if (Settings::shared().scrollStepsFrames()) step(n, false);
    };
    canvas_->onResize = [this] { layoutOverlays(); };
    canvas_->onAnimationStep = [this] { syncTitlebar(); };
    // Typing in the "go to frame" panel (characters as typed, any keyboard layout).
    canvas_->widget()->Bind(wxEVT_CHAR, [this](wxKeyEvent &e) {
        if (!jumpOpen_ || !jump_.focused) {
            e.Skip();
            return;
        }
        wxChar c = e.GetUnicodeKey();
        if (jump_.focused && c >= 32 && c != 127 && !e.ControlDown()) {
            jump_.insert(wxString(c));
            jump_.caretOn = true;
            jump_.setNeedsRender();
            canvas_->refresh();
        }
    });

    sidebar_->onJump = [this](const wxString &t) { jump(t); };
    sidebar_->onZoom = [this](int z) {
        applyZoom(z);
        canvas_->widget()->SetFocus();
    };
    sidebar_->onClose = [this] { toggleSidebar(); };
    sidebar_->onSubtitleTrack = [this](int i) {
        selectSubtitle(i);
        canvas_->widget()->SetFocus();
    };
    sidebar_->onEndEditing = [this] {
        canvas_->widget()->SetFocus();
        if (displayed_) updateFrameInfo(*displayed_, currentFrame_);
    };
    sidebar_->onMouseActivity = [this] { mouseActivity(); };
    sidebar_->onCopied = [this](const wxString &s) {
        setClipboardText(s);
        showOsd("Copied");
    };

    oscOffsetX_ = Settings::shared().oscOffsetX();
    oscOffsetY_ = Settings::shared().oscOffsetY();
    osdPinned_ = Settings::shared().pinOSD();
    osc_.setOpacity(1);
    shade_.setOpacity(1);
    osc_.speed = speed_;
    loadingBox_.text = utf8("Indexing frames…");
    loadingBox_.progress = 0;
    loadingTimer_.StartOnce(400);
    canvas_->widget()->SetFocus();
}

void PlayerFrame::layoutOverlays() {
    if (!canvas_) return;
    SizeD s = canvas_->sizeDIP();
    const double cw = s.x, ch = s.y;
    const double th = platform::titlebarOverlayHeight(this);
    // Floating controller
    double ow = std::min(OscOverlay::kWidth, cw - 24), oh = OscOverlay::kHeight;
    double halfW = std::max(0.0, (cw - ow) / 2 - 8);
    double maxY = std::max(0.0, ch - oh - kOscMargin - th - 8);
    oscOffsetX_ = std::clamp(oscOffsetX_, -halfW, halfW);
    oscOffsetY_ = std::clamp(oscOffsetY_, -kOscMargin + 8, maxY);
    RectD r{std::round((cw - ow) / 2 + oscOffsetX_), std::round(ch - kOscMargin - oscOffsetY_ - oh), std::max(1.0, ow), oh};
    if (r.x != osc_.rect.x || r.y != osc_.rect.y || r.w != osc_.rect.w) {
        osc_.rect = r;
        osc_.setNeedsRender();
    }
    osd_.rect.x = 12;
    osd_.rect.y = th + 10;
    centerBox_.layout(cw, ch);
    loadingBox_.layout(cw, ch);
    jump_.place(cw, th + 40);
    shade_.rect = {0, 0, cw, th};
    sidebar_->setTopInset(int(th));
    canvas_->overlaysChanged();
}

// MARK: Menus

void PlayerFrame::onMenu(wxCommandEvent &e) {
    using namespace commands;
    int id = e.GetId();
    if (id >= kRecentBase && id < kRecentClear) {
        App::get().openRecent(id - kRecentBase);
        return;
    }
    if (id == kRecentClear) {
        App::get().clearRecent();
        return;
    }
    if (id >= kAudioTrackBase && id < kSubtitleTrackBase) {
        selectAudioTrack(id - kAudioTrackBase - 1);
        return;
    }
    if (id >= kSubtitleTrackBase && id < kSpeedBase) {
        selectSubtitle(id - kSubtitleTrackBase - 1);
        return;
    }
    if (const Command *c = byId(id)) {
        // On macOS this window's menu bar stays up while a window without one (Settings, Welcome,
        // Encode) is in front: Close, Minimize, ... are for that window, not this one.
        CommandTarget t{this, this};
        if (c->scope != Command::Player) {
            wxTopLevelWindow *front = App::get().activeWindow();
            if (front && front != this) t = {App::get().activePlayer(), front};
        }
        if (!run(*c, t, false) && t.window != this) wxBell();
        return;
    }
    e.Skip();
}

void PlayerFrame::onMenuOpen(wxMenuEvent &e) {
    e.Skip();
    wxMenu *m = e.GetMenu();
    wxMenuBar *mb = GetMenuBar();
    if (!m || !mb) return;
    auto submenu = [mb](const char *tag) -> wxMenu * {
        const Command *c = commands::byTag(tag);
        wxMenuItem *it = c ? mb->FindItem(c->id) : nullptr;
        return it ? it->GetSubMenu() : nullptr;
    };
    if (m == submenu("recent")) App::get().fillRecentMenu(m);
    else if (m == submenu("audioTracks")) fillAudioTrackMenu(m);
    else if (m == submenu("subtitleTracks")) fillSubtitleTrackMenu(m);
    updateMenuState();
}

static void clearMenu(wxMenu *m) {
    while (m->GetMenuItemCount() > 0) m->Destroy(m->FindItemByPosition(0));
}

void PlayerFrame::fillAudioTrackMenu(wxMenu *m) {
    clearMenu(m);
    if (audioStreams_.empty()) {
        m->Append(wxID_ANY, "No Audio")->Enable(false);
        return;
    }
    m->AppendCheckItem(commands::kAudioTrackBase, "Off")->Check(audioSelection_ < 0);
    m->AppendSeparator();
    for (int i = 0; i < int(audioStreams_.size()); i++)
        m->AppendCheckItem(commands::kAudioTrackBase + 1 + i, audioTitle(audioStreams_[size_t(i)]))->Check(audioSelection_ == i);
}

void PlayerFrame::fillSubtitleTrackMenu(wxMenu *m) {
    clearMenu(m);
    auto opts = subtitleOptions();
    if (opts.empty()) {
        m->Append(wxID_ANY, "No Subtitles")->Enable(false);
        return;
    }
    m->AppendCheckItem(commands::kSubtitleTrackBase, "Off")->Check(subtitleSelection_ < 0);
    m->AppendSeparator();
    for (int i = 0; i < int(opts.size()); i++)
        m->AppendCheckItem(commands::kSubtitleTrackBase + 1 + i, subtitleTitle(opts[size_t(i)]))->Check(subtitleSelection_ == i);
}

void PlayerFrame::updateMenuState() {
    wxMenuBar *mb = GetMenuBar();
    if (!mb) return;
    CommandTarget t{this, this};
    for (const Command &c : commands::table()) {
        if (c.kind != Command::Item) continue;
        if (wxMenuItem *it = mb->FindItem(c.id)) {
            bool on = commands::canRun(c, t);
            if (it->IsEnabled() != on) it->Enable(on);
        }
    }
    auto setTitle = [mb](const char *tag, const wxString &title) {
        const Command *c = commands::byTag(tag);
        wxMenuItem *it = c ? mb->FindItem(c->id) : nullptr;
        if (!it || it->GetItemLabelText() == title) return;
        std::unique_ptr<wxAcceleratorEntry> a(it->GetAccel());
        it->SetItemLabel(title);
        if (a) it->SetAccel(a.get());
    };
    auto setCheck = [mb](const char *tag, bool on) {
        const Command *c = commands::byTag(tag);
        wxMenuItem *it = c ? mb->FindItem(c->id) : nullptr;
        if (it && it->IsCheckable() && it->IsChecked() != on) it->Check(on);
    };
    auto setEnabled = [mb](const char *tag, bool on) {
        const Command *c = commands::byTag(tag);
        wxMenuItem *it = c ? mb->FindItem(c->id) : nullptr;
        if (it && it->IsEnabled() != on) it->Enable(on);
    };
    setTitle("play", playing_ ? "Pause" : "Play");
    setTitle("fullscreen", IsFullScreen() ? "Exit Full Screen" : "Enter Full Screen");
    setCheck("float", HasFlag(wxSTAY_ON_TOP));
    setCheck("sidebar", sidebarVisible_);
    setCheck("pin", Settings::shared().pinOSD());
    setCheck("mute", Settings::shared().muted());
    setCheck("subtitles", subtitlesVisible_);
    setTitle("audioDelayReset", audioDelay_ == 0 ? wxString("Reset Audio Delay")
                                                 : wxString::Format("Reset Audio Delay (%+.1f s)", audioDelay_));
    setEnabled("audioDelayReset", audio_ && audioDelay_ != 0);
    setTitle("subtitleDelayReset", subtitleDelay_ == 0 ? wxString("Reset Subtitle Delay")
                                                       : wxString::Format("Reset Subtitle Delay (%+.1f s)", subtitleDelay_));
    setEnabled("subtitleDelayReset", subtitleTrack_ && subtitleDelay_ != 0);
    // What needs a picture on screen, a subtitle track or a text field.
    const bool loaded = isLoaded();
    setEnabled("saveFrame", loaded && displayed_.has_value());
    setEnabled("copyFrameInfo", loaded && displayed_.has_value());
    setEnabled("nextSubtitleTrack", loaded && !subtitleOptions().empty());
    for (const char *tag : {"subtitleLinePrev", "subtitleLineNext", "subtitleEarlier", "subtitleLater"})
        setEnabled(tag, loaded && subtitleTrack_ != nullptr);
    for (const char *tag : {"subtitles", "subtitleLarger", "subtitleSmaller", "subtitleSizeReset"}) setEnabled(tag, loaded);
    const bool editing = isEditingText() || (jumpOpen_ && jump_.focused);
    for (const char *tag : {"cut", "paste", "selectAll"}) setEnabled(tag, editing);
}

// MARK: Overlays

void PlayerFrame::showOsd(const wxString &text, const wxString &sub, double progress, double duration) {
    osd_.set(text, sub, progress, canvas_->sizeDIP().x - 24);
    osd_.fadeTo(1, 0.08);
    if (osdPinned_) osdHideTimer_.Stop();
    else osdHideTimer_.StartOnce(int(duration * 1000));
    canvas_->overlaysChanged();
}

void PlayerFrame::setOsdPinned(bool p) {
    osdPinned_ = p;
    if (p) osdHideTimer_.Stop();
    else if (osd_.opacity() > 0) osdHideTimer_.StartOnce(800);
}

void PlayerFrame::showCenterBox(const wxString &text, bool busy) {
    centerBox_.text = text;
    centerBox_.busy = busy;
    centerBox_.progress = -1;
    SizeD s = canvas_->sizeDIP();
    centerBox_.layout(s.x, s.y);
    centerBox_.setNeedsRender();
    centerBox_.setOpacity(1);
    if (busy && !spinTimer_.IsRunning()) spinTimer_.Start(80);
    if (!busy) spinTimer_.Stop();
    canvas_->overlaysChanged();
}

void PlayerFrame::hideCenterBox() {
    if (centerBox_.opacity() <= 0 && !spinTimer_.IsRunning()) return;
    centerBox_.setOpacity(0);
    centerBox_.busy = false;
    spinTimer_.Stop();
    canvas_->overlaysChanged();
}

void PlayerFrame::setPointerShape(wxStockCursor shape) {
    if (shape == pointerShape_ || cursorHidden_) return;
    pointerShape_ = shape;
    canvas_->widget()->SetCursor(shape == wxCURSOR_NONE ? wxNullCursor : wxCursor(shape));
}

void PlayerFrame::setOscHover(OscOverlay::Part p, double x) {
    const int seekFrame = p == OscOverlay::Part::SeekBar ? osc_.frameAtX(x) : -1;
    seekHoverX_ = x;
    if (osc_.hover != p || osc_.seekHover != seekFrame) {
        osc_.hover = p;
        osc_.seekHover = seekFrame;
        osc_.setNeedsRender();
        canvas_->refresh();
    }
    updateSeekTip(seekFrame);
    // The time / frame labels are clickable: a pointing hand over them.
    if (!jumpOpen_)
        setPointerShape(p == OscOverlay::Part::LeftLabel || p == OscOverlay::Part::RightLabel ? wxCURSOR_HAND
                                                                                                : wxCURSOR_NONE);
    wxString tip = osc_.tooltip(p);
    if (tip != tooltip_) {
        tooltip_ = tip;
        if (tip.empty()) canvas_->widget()->UnsetToolTip();
        else canvas_->widget()->SetToolTip(tip);
    }
}

bool PlayerFrame::overlayMouse(wxMouseEvent &e, double x, double y) {
    using Part = OscOverlay::Part;
    const wxEventType t = e.GetEventType();
    const bool down = t == wxEVT_LEFT_DOWN || t == wxEVT_LEFT_DCLICK;
    if (t == wxEVT_MOUSEWHEEL || t == wxEVT_MAGNIFY) {
        // Scrolling or pinching over the controller or a panel does nothing.
        if (oscPressed_ != Part::None) return true;
        if (jumpOpen_ && jump_.rect.contains(x, y)) return true;
        return controlsVisible_ && osc_.opacity() > 0.05 && engine_ && osc_.hitTest(x, y) != Part::None;
    }
    if (jumpOpen_) {
        const double lx = x - jump_.rect.x, ly = y - jump_.rect.y;
        const bool inField = jump_.rect.contains(x, y) && jump_.fieldRect().contains(lx, ly);
        auto changed = [this] {
            jump_.caretOn = true;
            jump_.setNeedsRender();
            canvas_->refresh();
        };
        if (jumpSelecting_ && (t == wxEVT_MOTION || t == wxEVT_LEFT_UP)) {
            jump_.moveTo(jump_.indexAt(lx), true); // drag selects
            if (t == wxEVT_LEFT_UP) jumpSelecting_ = false;
            changed();
            return true;
        }
        if (t == wxEVT_MOTION) setPointerShape(inField ? wxCURSOR_IBEAM : wxCURSOR_NONE);
        if (down) {
            if (!jump_.rect.contains(x, y)) {
                // Like a native text field: a click elsewhere takes the keys away from the field
                // and acts on the video as usual; the panel stays until Return or Esc.
                if (jump_.focused) {
                    jump_.focused = false;
                    changed();
                    updateMenuState();
                }
                return false;
            }
            jump_.focused = true;
            canvas_->widget()->SetFocus();
            if (inField) {
                if (t == wxEVT_LEFT_DCLICK) {
                    jump_.selectAll();
                } else {
                    jump_.moveTo(jump_.indexAt(lx), e.ShiftDown());
                    jumpSelecting_ = true;
                }
            }
            changed();
            updateMenuState();
            return true;
        }
        if (jump_.rect.contains(x, y)) return true;
    }
    if (t == wxEVT_LEAVE_WINDOW) {
        if (oscPressed_ == Part::None) setOscHover(Part::None);
        return false;
    }
    // A press on the controller is followed until the button goes up.
    if (oscPressed_ != Part::None) {
        if (t == wxEVT_MOTION) {
            if (oscPressed_ == Part::SeekBar) {
                setOscHover(Part::SeekBar, x);
                scrub(osc_.frameAtX(x), false);
            } else if (oscPressed_ == Part::Volume) {
                setVolume(osc_.volumeAt(x), true);
            } else if (oscDragging_) {
                double dx = x - oscDragLastX_, dy = y - oscDragLastY_;
                if (dx != 0 || dy != 0) {
                    if (std::fabs(dx) + std::fabs(dy) > 0.5) oscDragMoved_ = true;
                    oscDragLastX_ = x;
                    oscDragLastY_ = y;
                    moveOsc(dx, dy);
                }
            } else {
                Part over = osc_.hitTest(x, y) == oscPressed_ ? oscPressed_ : Part::None;
                if (osc_.pressed != over) {
                    osc_.pressed = over;
                    osc_.setNeedsRender();
                    canvas_->refresh();
                }
            }
            return true;
        }
        if (t == wxEVT_LEFT_UP) {
            Part p = oscPressed_, over = osc_.hitTest(x, y);
            bool moved = oscDragMoved_;
            oscPressed_ = Part::None;
            osc_.pressed = Part::None;
            oscDragging_ = oscDragMoved_ = false;
            if (p == Part::SeekBar) scrub(osc_.frameAtX(x), true);
            else if (p == Part::LeftLabel || p == Part::RightLabel) {
                if (!moved) oscAction(p);
            } else if (p != Part::Background && p != Part::Volume && over == p) oscAction(p);
            osc_.setNeedsRender();
            canvas_->refresh();
            restartHideTimer();
            return true;
        }
        return true;
    }
    const bool active = controlsVisible_ && osc_.opacity() > 0.05 && engine_;
    if (!active) return false;
    const Part part = osc_.hitTest(x, y);
    if (t == wxEVT_MOTION) {
        setOscHover(part, x);
        return part != Part::None;
    }
    if (down) {
        if (part == Part::None) return false;
        oscPressed_ = part;
        switch (part) {
        case Part::SeekBar:
            setOscHover(Part::SeekBar, x);
            scrub(osc_.frameAtX(x), false);
            break;
        case Part::Volume:
            // Disabled without audio: no drag either.
            if (osc_.audioAvailable) setVolume(osc_.volumeAt(x), true);
            else oscPressed_ = Part::None;
            break;
        case Part::Background:
        case Part::LeftLabel:
        case Part::RightLabel:
            oscDragging_ = true;
            oscDragMoved_ = false;
            oscDragLastX_ = x;
            oscDragLastY_ = y;
            break;
        case Part::Speed:
            oscPressed_ = Part::None;
            CallAfter([this] { showSpeedMenu(); });
            break;
        default:
            if (part == Part::Mute && !osc_.audioAvailable) {
                oscPressed_ = Part::None;
                break;
            }
            osc_.pressed = part;
            osc_.setNeedsRender();
            canvas_->refresh();
            break;
        }
        return true;
    }
    if (t == wxEVT_LEFT_UP || t == wxEVT_RIGHT_DOWN || t == wxEVT_RIGHT_UP) return part != Part::None;
    return false;
}

void PlayerFrame::oscAction(OscOverlay::Part p) {
    using Part = OscOverlay::Part;
    switch (p) {
    case Part::PrevKey: goKeyframe(-1); break;
    case Part::Prev: step(-1, false); break;
    case Part::Play: playPause(); break;
    case Part::Next: step(1, false); break;
    case Part::NextKey: goKeyframe(1); break;
    case Part::Sidebar: toggleSidebar(); break;
    case Part::FullScreen: toggleFullScreen(); break;
    case Part::Mute: toggleMute(); break;
    case Part::LeftLabel:
        Settings::shared().setOscShowsTime(!Settings::shared().oscShowsTime());
        if (displayed_) updateOscLabels(*displayed_);
        break;
    case Part::RightLabel:
        Settings::shared().setOscShowsRemaining(!Settings::shared().oscShowsRemaining());
        if (displayed_) updateOscLabels(*displayed_);
        break;
    default: break;
    }
    restartHideTimer();
}

/// Screen readers see the drawn controller as buttons, sliders and text, with
/// the labels native controls would have.
void PlayerFrame::setUpAccessibility() {
    using A = platform::AccessibleItem;
    using Part = OscOverlay::Part;
    auto rectOf = [this](Part p) -> std::optional<wxRect> {
        if (!engine_ || !osc_.isPartVisible(p)) return std::nullopt;
        RectD r = osc_.partRect(p);
        if (r.w <= 0 || r.h <= 0) return std::nullopt;
        wxWindow *w = canvas_->widget();
        const double k = canvas_->dipScale();
        wxPoint a = w->FromPhys(wxPoint(int(std::lround(r.x * k)), int(std::lround(r.y * k))));
        wxPoint b = w->FromPhys(wxPoint(int(std::lround(r.right() * k)), int(std::lround(r.bottom() * k))));
        return wxRect(a, b - wxSize(1, 1));
    };
    std::vector<A> items;
    auto button = [&](Part p) {
        A a;
        a.label = [this, p] { return osc_.tooltip(p); };
        a.rect = [rectOf, p] { return rectOf(p); };
        a.press = [this, p] { oscAction(p); };
        if (p == Part::Mute) a.enabled = [this] { return osc_.audioAvailable; };
        items.push_back(std::move(a));
    };
    for (Part p : {Part::PrevKey, Part::Prev, Part::Play, Part::Next, Part::NextKey}) button(p);
    {
        A a;
        a.role = A::Slider;
        a.label = [] { return wxString("Position"); };
        a.value = [this] { return osc_.leftLabel; };
        a.rect = [rectOf] { return rectOf(Part::SeekBar); };
        a.adjust = [this](int d) { step(d, false); };
        items.push_back(std::move(a));
    }
    for (Part p : {Part::LeftLabel, Part::RightLabel}) {
        A a;
        a.role = A::Text;
        a.label = [this, p] { return osc_.tooltip(p); };
        a.value = [this, p] { return p == Part::LeftLabel ? osc_.leftLabel : osc_.rightLabel; };
        a.rect = [rectOf, p] { return rectOf(p); };
        a.press = [this, p] { oscAction(p); };
        items.push_back(std::move(a));
    }
    button(Part::Mute);
    {
        A a;
        a.role = A::Slider;
        a.label = [] { return wxString("Volume"); };
        a.value = [this] { return wxString::Format("%d%%", int(std::lround(osc_.volume * 100))); };
        a.rect = [rectOf] { return rectOf(Part::Volume); };
        a.enabled = [this] { return osc_.audioAvailable; };
        a.adjust = [this](int d) {
            if (!osc_.audioAvailable) return;
            if (d > 0) volumeUp();
            else volumeDown();
        };
        items.push_back(std::move(a));
    }
    {
        A a;
        a.role = A::PopUp;
        a.label = [] { return wxString("Playback speed"); };
        a.value = [this] { return wxString::Format("%g", std::fabs(osc_.speed)) + utf8(osc_.speed < 0 ? "× reverse" : "×"); };
        a.rect = [rectOf] { return rectOf(Part::Speed); };
        a.press = [this] { showSpeedMenu(); };
        items.push_back(std::move(a));
    }
    button(Part::Sidebar);
    button(Part::FullScreen);
    platform::setAccessibleItems(canvas_->widget(), std::move(items));
}

void PlayerFrame::showSpeedMenu() {
    wxMenu m;
    const auto &speeds = Settings::speeds();
    double current = playing_ ? std::fabs(rate_) : speed_;
    for (size_t i = 0; i < speeds.size(); i++)
        m.AppendCheckItem(commands::kSpeedBase + int(i), wxString::Format(utf8("%g×"), speeds[i]))
            ->Check(std::fabs(speeds[i] - current) < 1e-9);
    RectD r = osc_.partRect(OscOverlay::Part::Speed);
    double k = canvas_->dipScale();
    wxWindow *w = canvas_->widget();
    wxPoint pos = w->FromPhys(wxPoint(int(r.x * k), int((r.y + r.h + 4) * k)));
    hideTimer_.Stop();
    int id = w->GetPopupMenuSelectionFromUser(m, pos);
    if (id >= commands::kSpeedBase && id < commands::kSpeedBase + int(speeds.size()))
        changeSpeed(speeds[size_t(id - commands::kSpeedBase)]);
    restartHideTimer();
}

void PlayerFrame::scrub(int f, bool done) {
    const MediaIndex *idx = index();
    // While indexing, the seek bar stands for the whole file: nothing happens in the part of it that
    // is not indexed yet (its tip says so).
    if (idx && f < idx->count()) {
        // IINA: clicking / dragging the seek bar while playing keeps playing from the new position.
        if (playing_) {
            scrubResumeRate_ = rate_;
            pause();
        }
        go(f, f >= focus_ ? 1 : -1, true);
    }
    if (done && scrubResumeRate_) {
        double r = *scrubResumeRate_;
        scrubResumeRate_.reset();
        play(r);
    }
}

// MARK: Controls visibility (IINA: show on mouse movement, fade out when idle)

void PlayerFrame::mouseActivity() {
    if (cursorHidden_) {
        canvas_->widget()->SetCursor(wxNullCursor);
        cursorHidden_ = false;
        pointerShape_ = wxCURSOR_NONE;
    }
    setControlsVisible(true);
    restartHideTimer();
}

void PlayerFrame::mouseLeftWindow() { hideTimer_.StartOnce(400); }

void PlayerFrame::mouseCaptureLost() {
    // No button-up follows: end the press here, or the next mouse moves would go on seeking, moving
    // the controller or selecting. A seek bar drag ends as if released (playing again if it was).
    if (closing_->load()) return;
    jumpSelecting_ = false;
    oscPressed_ = OscOverlay::Part::None;
    osc_.pressed = OscOverlay::Part::None;
    oscDragging_ = oscDragMoved_ = false;
    if (scrubResumeRate_) {
        double r = *scrubResumeRate_;
        scrubResumeRate_.reset();
        play(r);
    }
    osc_.setNeedsRender();
    canvas_->refresh();
    restartHideTimer();
}

void PlayerFrame::restartHideTimer() {
    hideTimer_.Stop();
    double d = Settings::shared().controlsHideDelay();
    if (d <= 0) return;
    hideTimer_.StartOnce(int(d * 1000));
}

bool PlayerFrame::isEditingText() const {
    wxWindow *f = wxWindow::FindFocus();
    return f && dynamic_cast<wxTextCtrl *>(f) && wxGetTopLevelParent(f) == this;
}

void PlayerFrame::autoHide() {
    if (!source_) return;
    wxPoint m = wxGetMousePosition();
    wxWindow *w = canvas_->widget();
    wxPoint p = w->ScreenToClient(m);
    bool inside = wxRect(w->GetClientSize()).Contains(p);
    double k = canvas_->dipScale();
    wxPoint pp = w->ToPhys(p);
    bool overOsc = inside && osc_.rect.contains(pp.x / k, pp.y / k);
    bool overSidebar = sidebarVisible_ && sideHolder_->GetScreenRect().Contains(m);
    if (overOsc || overSidebar || jumpOpen_ || isEditingText() || oscPressed_ != OscOverlay::Part::None) {
        restartHideTimer();
        return;
    }
    setControlsVisible(false);
}

void PlayerFrame::setControlsVisible(bool v) {
    if (v == controlsVisible_) return;
    controlsVisible_ = v;
    double d = v ? 0.12 : 0.35;
    osc_.fadeTo(v ? 1 : 0, d);
    shade_.fadeTo(v ? 1 : 0, d);
    if (!v) {
        seekTip_.setOpacity(0);
        osc_.hover = OscOverlay::Part::None;
        osc_.seekHover = -1;
        osc_.setNeedsRender();
        if (!jumpOpen_) setPointerShape(wxCURSOR_NONE);
        if (IsFullScreen()) {
#if defined(__WXOSX__)
            platform::hideCursorUntilMouseMoves();
#else
            canvas_->widget()->SetCursor(wxCursor(wxCURSOR_BLANK));
            cursorHidden_ = true;
#endif
        }
    }
    canvas_->overlaysChanged();
}

void PlayerFrame::syncTitlebar() {
    if (!IsFullScreen()) platform::setTitlebarAlpha(this, shade_.opacity());
}

void PlayerFrame::moveOsc(double dx, double dy) {
    oscOffsetX_ += dx;
    oscOffsetY_ -= dy;
    layoutOverlays();
    Settings::shared().setOscOffset(oscOffsetX_, oscOffsetY_);
    restartHideTimer();
}

void PlayerFrame::updateSeekTip(int f) {
    const MediaIndex *idx = index();
    if (f < 0 || !idx || !controlsVisible_) {
        if (seekTip_.opacity() > 0) {
            seekTip_.setOpacity(0);
            canvas_->refresh();
        }
        return;
    }
    if (f >= idx->count()) { // the part of the seek bar that is not indexed yet
        seekTip_.text = indexingText();
        seekTip_.place(seekHoverX_, osc_.rect.y, canvas_->sizeDIP().x);
    } else {
        seekTip_.text = wxString::Format("%d   %s", f + base(), formatTime(idx->time(f)));
        seekTip_.place(osc_.xForFrame(f), osc_.rect.y, canvas_->sizeDIP().x);
    }
    seekTip_.setOpacity(1);
    canvas_->refresh();
}

// MARK: Loading

void PlayerFrame::startLoading() {
    std::string path = U(path_);
    auto closing = closing_;
    std::weak_ptr<int> alive = alive_;
    PlayerFrame *self = this;
    // Tests: a slower scan, to look at the window while it indexes.
    int slowMs = 0;
    if (App::get().testMode) {
        if (const char *v = std::getenv("TPLAYER_TEST_INDEX_DELAY_MS")) slowMs = std::atoi(v);
    }
    runInBackground([path, closing, alive, self, slowMs] {
        try {
            // Always multi-threaded software decoding (frame-exact with every codec).
            auto src = std::make_shared<VideoSource>(path, VideoSource::Deferred{});
            auto [found, best] = AudioDecoder::streams(path);
            std::vector<AudioStreamInfo> streams = found;
            std::shared_ptr<AudioDecoder> decoder;
            int sel = -1;
            if (best) {
                try {
                    decoder = std::make_shared<AudioDecoder>(path, streams[size_t(*best)].streamIndex);
                    sel = *best;
                } catch (...) {
                }
            }
            // The window opens on the first partial index; the scan goes on meanwhile.
            bool loaded = false;
            double lastReport = 0;
            VideoSource::ScanResult result = src->scan(
                [&](double frac, std::shared_ptr<const MediaIndex> partial) {
                    // (Before the partial index it came with: the seek bar is laid out from both.)
                    if (partial || frac - lastReport >= 0.01 || frac >= 1) {
                        lastReport = frac;
                        postToUI([alive, self, frac] {
                            if (alive.lock()) self->indexProgressed(frac);
                        });
                    }
                    if (partial && !loaded) {
                        loaded = true;
                        postToUI([alive, self, src, partial, streams, sel, decoder] {
                            if (alive.lock()) self->didLoad(src, partial, streams, sel, decoder);
                        });
                    } else if (partial) {
                        postToUI([alive, self, partial] {
                            if (alive.lock()) self->indexGrew(partial);
                        });
                    }
                    if (slowMs > 0 && frac < 1) std::this_thread::sleep_for(std::chrono::milliseconds(slowMs));
                    return closing->load();
                },
                true);
            postToUI([alive, self, src, result, loaded, streams, sel, decoder] {
                if (!alive.lock()) return;
                if (!loaded) self->didLoad(src, result.index, streams, sel, decoder);
                self->indexDone(result);
            });
        } catch (const VideoError &e) {
            if (e.kind == VideoError::Cancelled) return;
            wxString msg = wxString::FromUTF8(e.what());
            postToUI([alive, self, msg] {
                if (alive.lock()) self->loadFailed(msg);
            });
        } catch (const std::exception &e) {
            wxString msg = wxString::FromUTF8(e.what());
            postToUI([alive, self, msg] {
                if (alive.lock()) self->loadFailed(msg);
            });
        }
    });
}

void PlayerFrame::indexProgressed(double frac) {
    if (closing_->load()) return;
    indexProgress_ = frac;
    if (!engine_) {
        loadingBox_.progress = frac;
        loadingBox_.setNeedsRender();
        canvas_->refresh();
        return;
    }
    if (!indexing_) return;
    if (notice_.opacity() > 0) {
        notice_.text = indexingText();
        notice_.place(osc_.rect.x + osc_.rect.w / 2, osc_.rect.y, canvas_->sizeDIP().x);
    }
    if (seekTip_.opacity() > 0 && osc_.hover == OscOverlay::Part::SeekBar) updateSeekTip(osc_.seekHover);
    canvas_->refresh();
}

void PlayerFrame::indexGrew(std::shared_ptr<const MediaIndex> idx) {
    if (closing_->load() || !source_ || !engine_ || !indexing_) return;
    source_->index = idx;
    engine_->setIndex(idx);
    osc_.frameCount = idx->count();
    osc_.indexedShare = indexedShare();
    osc_.setNeedsRender();
    // The seek bar was laid out again: what is under the pointer now.
    if (osc_.hover == OscOverlay::Part::SeekBar) setOscHover(OscOverlay::Part::SeekBar, seekHoverX_);
    canvas_->refresh();
    if (changeSearch_) continueChangeSearch(); // it waits at the end of the indexed part
    if (sidebarVisible_) fillFileInfo();
}

void PlayerFrame::indexDone(VideoSource::ScanResult r) {
    if (closing_->load() || !source_ || !engine_) return;
    std::shared_ptr<const MediaIndex> old = source_->index;
    bool renumbered = old != r.index && !old->isPrefixOf(*r.index);
    if (renumbered) {
        // Not expected (a damaged file whose timestamps go backwards): the frames were numbered
        // differently while indexing. Go on from the same picture under its final number.
        wxLogDebug("TPlayer: frame numbers changed when indexing finished");
        double resume = playing_ ? rate_ : 0;
        if (playing_) pause();
        changeSearch_.reset();
        const FrameEntry &e = old->frames[size_t(std::clamp(focus_, 0, old->count() - 1))];
        focus_ = std::clamp(r.index->frameIndex(e.pos, e.pts).value_or(focus_), 0, r.index->count() - 1);
        displayed_.reset();
        currentFrame_.reset();
        source_->index = r.index;
        indexing_ = false;
        engine_->setIndex(r.index, true);
        go(focus_, direction_, false);
        if (resume != 0) play(resume);
    } else {
        source_->index = r.index;
        indexing_ = false;
        if (old != r.index) engine_->setIndex(r.index);
    }
    osc_.frameCount = r.index->count();
    osc_.keyframes = r.index->keyframes;
    osc_.indexedShare = -1;
    osc_.setNeedsRender();
    if (notice_.opacity() > 0) {
        noticeTimer_.Stop();
        notice_.fadeTo(0, 0.2);
    }
    if (osc_.hover == OscOverlay::Part::SeekBar) setOscHover(OscOverlay::Part::SeekBar, seekHoverX_);
    fillFileInfo();
    if (displayed_) updateFrameInfo(*displayed_, currentFrame_);
    if (changeSearch_) continueChangeSearch();
    // Subtitle streams of the file itself are collected by the scan.
    source_->subtitles = r.subtitles;
    if (r.subtitles) {
        subtitleSources_.insert(subtitleSources_.begin(), r.subtitles);
        if (subtitleSelection_ >= 0) subtitleSelection_ += int(r.subtitles->streams.size()); // options moved down
        if (subtitleSelection_ < 0 && !subtitleTrack_) selectDefaultSubtitle();
        else updateSubtitleInfo();
    }
    canvas_->overlaysChanged();
}

double PlayerFrame::indexedShare() const {
    const MediaIndex *idx = index();
    if (!idx || !source_) return 0;
    const double indexed = idx->totalDuration();
    double total = source_->info.headerDuration;
    // A file that does not tell its length: as long as the part read so far, scaled up to the whole file.
    if (total <= 0) total = indexed / std::max(indexProgress_, 1e-3);
    return total > 0 ? std::clamp(indexed / total, 0.0, 1.0) : 0;
}

wxString PlayerFrame::indexingText() const {
    return wxString::Format(utf8("Indexing frames… %d%%"), int(std::floor(indexProgress_ * 100)));
}

void PlayerFrame::showIndexingNotice() {
    notice_.text = indexingText();
    notice_.place(osc_.rect.x + osc_.rect.w / 2, osc_.rect.y, canvas_->sizeDIP().x);
    notice_.fadeTo(1, 0.08);
    noticeTimer_.StartOnce(1500);
    canvas_->overlaysChanged();
}

bool PlayerFrame::notIndexedYet(int i) {
    const MediaIndex *idx = index();
    if (!indexing_ || !idx || i < idx->count()) return false;
    showIndexingNotice();
    return true;
}

bool PlayerFrame::notIndexedYet(double t) {
    const MediaIndex *idx = index();
    if (!indexing_ || !idx || idx->coversTime(t)) return false;
    showIndexingNotice();
    return true;
}

void PlayerFrame::loadFailed(const wxString &message) {
    if (closing_->load()) return;
    loadingTimer_.Stop();
    loadingBox_.setOpacity(0);
    canvas_->refresh();
    if (App::get().testMode) wxLogMessage("TPlayer: %s", message);
    else wxMessageBox(message, "TPlayer", wxOK | wxICON_ERROR, this);
    // Not vetoable: another window's message may still be up (several files failing at once).
    Close(true);
}

void PlayerFrame::didLoad(std::shared_ptr<VideoSource> src, std::shared_ptr<const MediaIndex> idx,
                          std::vector<AudioStreamInfo> streams, int audioSel, std::shared_ptr<AudioDecoder> decoder) {
    if (closing_->load()) return;
    source_ = std::move(src);
    source_->index = idx;
    indexing_ = !idx->complete;
    audioStreams_ = std::move(streams);
    audioSelection_ = decoder ? audioSel : -1;
    if (decoder) attachAudio(decoder);
    engine_ = std::make_unique<DecodeEngine>(source_, int64_t(Settings::shared().cacheMB()) << 20,
                                             [](std::function<void()> f) { postToUI(std::move(f)); });
    engine_->onUpdate = [this] { engineUpdated(); };
    CacheBudget::shared().add(engine_.get());
    engine_->start();

    loadingTimer_.Stop();
    loadingBox_.setOpacity(0);
    osc_.frameCount = index()->count();
    osc_.keyframes = indexing_ ? std::vector<int>() : index()->keyframes;
    osc_.indexedShare = indexing_ ? indexedShare() : -1;
    osc_.speed = speed_;
    osc_.setNeedsRender();
    canvas_->setSampleAspect(source_->info.sampleAspect);
    Settings::shared().addRecentFile(path_);
    platform::noteRecentDocument(path_);
    sizeWindowToVideo();
    fillFileInfo();
    updateVolumeUI();
    canvas_->widget()->SetFocus();
    statusTimer_.Start(250);
    setUpSubtitles();
    go(0, 1);
    // IINA: a file starts playing as soon as it is opened (Settings: "When a file opens").
    if (Settings::shared().playOnOpen()) play(speed_);
    updateStatus();
    restartHideTimer();
    updateMenuState();
}

void PlayerFrame::sizeWindowToVideo() {
    const StreamInfo &info = source_->info;
    if (info.width <= 0 || info.height <= 0) return;
    aspectW_ = info.width * info.sampleAspect;
    aspectH_ = info.height;
    updateAspectLock();
    if (IsFullScreen() || IsMaximized()) return;
    wxRect avail = wxDisplay(this).GetClientArea();
    double vw = aspectW_, vh = aspectH_;
    double s = std::min({1.0, avail.width * 0.85 / vw, avail.height * 0.85 / vh});
    wxSize minSize = FromDIP(wxSize(480, 270));
    SetClientSize(wxSize(std::max(minSize.x, int(vw * s)), std::max(minSize.y, int(vh * s))));
    Centre();
}

void PlayerFrame::updateAspectLock() {
    bool lock = aspectW_ > 0 && !sidebarVisible_ && !IsFullScreen();
    platform::setContentAspectRatio(this, lock ? aspectW_ : 0, lock ? aspectH_ : 0);
}

#if defined(__WXMSW__)
WXLRESULT PlayerFrame::MSWWindowProc(WXUINT msg, WXWPARAM wParam, WXLPARAM lParam) {
    // Resizing keeps the picture's aspect ratio (as the macOS window does).
    if (msg == WM_SIZING && aspectW_ > 0 && !sidebarVisible_ && !IsFullScreen()) {
        RECT *r = reinterpret_cast<RECT *>(lParam);
        wxSize chrome = GetSize() - GetClientSize();
        double a = aspectW_ / aspectH_;
        int cw = r->right - r->left - chrome.x, ch = r->bottom - r->top - chrome.y;
        switch (wParam) {
        case WMSZ_TOP:
        case WMSZ_BOTTOM:
            cw = int(std::lround(ch * a));
            r->right = r->left + cw + chrome.x;
            break;
        default:
            ch = int(std::lround(cw / a));
            if (wParam == WMSZ_TOP || wParam == WMSZ_TOPLEFT || wParam == WMSZ_TOPRIGHT) r->top = r->bottom - ch - chrome.y;
            else r->bottom = r->top + ch + chrome.y;
            break;
        }
        return TRUE;
    }
    return wxFrame::MSWWindowProc(msg, wParam, lParam);
}
#endif

// MARK: Navigation

void PlayerFrame::go(int i, int d, bool announce) {
    if (!engine_ || notIndexedYet(i)) return;
    changeSearch_.reset();
    if (!playing_ && audio_) {
        audio_->prewarm(); // likely to play from here soon
        audioIdleTimer_.StartOnce(120000);
    }
    focus_ = clampFrame(i);
    direction_ = d >= 0 ? 1 : -1;
    if (announce) announceNext_ = true;
    engine_->setFocus(focus_, direction_, false);
    refreshDisplay();
}

void PlayerFrame::step(int n, bool isRepeat) {
    if (!engine_) return;
    if (playing_) pause();
    // When the key is held, never run ahead of what is on screen: every frame gets shown.
    if (isRepeat && displayed_ != focus_) return;
    go(focus_ + n, n >= 0 ? 1 : -1);
}

void PlayerFrame::seekSeconds(double s, bool isRepeat) {
    const MediaIndex *idx = index();
    if (!idx || !engine_) return;
    // Held key: do not queue up seeks faster than frames reach the screen.
    if (isRepeat && displayed_ != focus_) return;
    double t = idx->time(focus_) + s;
    if (notIndexedYet(t)) return;
    int target = t <= 0 ? 0 : idx->frameIndexAtTime(t);
    if (!playing_) {
        go(target, s >= 0 ? 1 : -1);
        return;
    }
    // Keeps playing (IINA).
    focus_ = target;
    playOrigin_ = target;
    announceNext_ = true;
    anchorHost_ = now();
    anchorMedia_ = rate_ > 0 ? idx->time(target) + 1e-6 : idx->time(target) + idx->duration(target) - 1e-6;
    engine_->setFocus(target, rate_ > 0 ? 1 : -1, true, std::fabs(rate_));
    if (auto f = engine_->frame(target)) showFrame(f);
    syncAudio();
}

std::optional<int> PlayerFrame::parseTarget(const wxString &text) const {
    const MediaIndex *idx = index();
    if (!idx) return std::nullopt;
    wxString s = text;
    s.Trim().Trim(false);
    if (s.empty()) return std::nullopt;
    auto number = [](const wxString &p, double &v) { return !p.empty() && p.ToCDouble(&v); };
    // A time past the part indexed so far: count(), which go() reports as not indexed yet.
    auto atTime = [idx](double t) { return idx->coversTime(t) ? idx->frameIndexAtTime(t) : idx->count(); };
    if (s.Contains(":")) {
        double t = 0;
        int used = 0;
        wxArrayString parts = wxSplit(s, ':', 0);
        for (const wxString &part : parts) {
            if (part.empty()) continue; // empty fields are skipped: "1::23" and ":23" are accepted
            double v = 0;
            if (!number(part, v)) return std::nullopt;
            t = t * 60 + v;
            used++;
        }
        if (used == 0) return std::nullopt;
        return atTime(t);
    }
    if (s.Last() == 's' || s.Last() == 'S') {
        double v = 0;
        if (number(s.Left(s.length() - 1), v)) return atTime(v);
    }
    long n = 0;
    if (s.ToLong(&n)) return int(n) - base();
    return std::nullopt;
}

void PlayerFrame::jump(const wxString &text) {
    auto t = parseTarget(text);
    if (!t) {
        wxBell();
        return;
    }
    if (notIndexedYet(*t)) return;
    if (playing_) pause();
    go(*t, *t >= focus_ ? 1 : -1);
}

void PlayerFrame::engineUpdated() {
    if (changeSearch_) {
        continueChangeSearch();
        return;
    }
    if (!playing_) refreshDisplay();
}

void PlayerFrame::refreshDisplay() {
    if (!engine_) return;
    if (auto f = engine_->frame(focus_)) showFrame(f);
    else if (engine_->isMissing(focus_)) showUndecodable(focus_);
    else if (!playing_) scheduleWaitingIndicator();
}

void PlayerFrame::showFrame(const FramePtr &f) {
    cancelWaitingIndicator();
    hideCenterBox();
    canvas_->setDimmed(false);
    bool changed = displayed_ != f->index || currentFrame_ != f;
    displayed_ = f->index;
    currentFrame_ = f;
    if (changed) canvas_->setFrame(f);
    updateSubtitle(); // same paint as the picture
    if (osc_.position != f->index) {
        osc_.position = f->index;
        osc_.setNeedsRender();
    }
    updateFrameInfo(f->index, f);
    if (announceNext_ || osdPinned_) {
        announceNext_ = false;
        announceFrame(f->index, f);
    }
    updatePixelInfo();
}

void PlayerFrame::showUndecodable(int i) {
    cancelWaitingIndicator();
    displayed_ = i;
    currentFrame_.reset();
    canvas_->setFrame(nullptr);
    canvas_->setDimmed(false);
    updateSubtitle();
    osc_.position = i;
    osc_.setNeedsRender();
    showCenterBox(wxString::Format("Frame %d cannot be decoded (no usable reference picture)", i + base()), false);
    updateFrameInfo(i, nullptr);
    if (announceNext_ || osdPinned_) {
        announceNext_ = false;
        announceFrame(i, nullptr);
    }
    updatePixelInfo();
}

void PlayerFrame::scheduleWaitingIndicator() {
    if (!waitTimer_.IsRunning()) waitTimer_.StartOnce(120);
}

void PlayerFrame::cancelWaitingIndicator() {
    waitTimer_.Stop();
    if (centerBox_.busy) hideCenterBox();
}

void PlayerFrame::goKeyframe(int dir, bool isRepeat) {
    const MediaIndex *idx = index();
    if (!idx) return;
    if (isRepeat && displayed_ != focus_) return;
    auto k = dir > 0 ? idx->nextKeyframe(focus_) : idx->previousKeyframe(focus_);
    if (!k && dir > 0 && notIndexedYet(idx->count())) return; // perhaps in the part not indexed yet
    if (playing_) pause();
    if (k) go(*k, dir);
}

void PlayerFrame::firstFrame() {
    if (playing_) pause();
    go(0, 1);
}

void PlayerFrame::lastFrame() {
    if (!index() || notIndexedYet(index()->count())) return;
    if (playing_) pause();
    go(index()->count() - 1, -1);
}

void PlayerFrame::goToFrame() {
    if (!engine_) return;
    jump_.clear();
    jump_.focused = true;
    jump_.caretOn = true;
    jumpOpen_ = true;
    layoutOverlays();
    jump_.setNeedsRender();
    jump_.setOpacity(1);
    caretTimer_.Start(530);
    canvas_->widget()->SetFocus();
    setControlsVisible(true);
    canvas_->overlaysChanged();
    updateMenuState(); // Cut / Paste / Select All
}

void PlayerFrame::closeJumpPanel() {
    if (!jumpOpen_) return;
    jumpOpen_ = false;
    jumpSelecting_ = false;
    setPointerShape(wxCURSOR_NONE);
    caretTimer_.Stop();
    jump_.setOpacity(0);
    canvas_->widget()->SetFocus();
    canvas_->overlaysChanged();
    restartHideTimer();
    updateMenuState();
}

void PlayerFrame::jumpKey(wxKeyEvent &e) {
    const int code = e.GetKeyCode();
    const int mods = e.GetModifiers();
    const bool cmd = mods & wxMOD_CONTROL, shift = mods & wxMOD_SHIFT, alt = mods & wxMOD_ALT;
    auto changed = [this] {
        jump_.caretOn = true;
        jump_.setNeedsRender();
        canvas_->refresh();
    };
    const int end = int(jump_.text.length());
    // Caret movement as in a native text field (⌥ / Ctrl: by word; ⌘ on macOS: to the ends).
#if defined(__WXOSX__)
    const bool lineMod = cmd, wordMod = alt;
#else
    const bool lineMod = false, wordMod = cmd;
#endif
    switch (code) {
    case WXK_LEFT:
    case WXK_NUMPAD_LEFT:
        if (lineMod) jump_.moveTo(0, shift);
        else if (wordMod) jump_.moveTo(jump_.wordLeft(), shift);
        else if (jump_.hasSelection() && !shift) jump_.moveTo(jump_.selectionStart(), false);
        else jump_.moveTo(jump_.caret - 1, shift);
        return changed();
    case WXK_RIGHT:
    case WXK_NUMPAD_RIGHT:
        if (lineMod) jump_.moveTo(end, shift);
        else if (wordMod) jump_.moveTo(jump_.wordRight(), shift);
        else if (jump_.hasSelection() && !shift) jump_.moveTo(jump_.selectionEnd(), false);
        else jump_.moveTo(jump_.caret + 1, shift);
        return changed();
    case WXK_HOME:
    case WXK_NUMPAD_HOME:
    case WXK_UP:
        jump_.moveTo(0, shift);
        return changed();
    case WXK_END:
    case WXK_NUMPAD_END:
    case WXK_DOWN:
        jump_.moveTo(end, shift);
        return changed();
    case WXK_BACK:
        if (lineMod && !jump_.hasSelection()) jump_.anchor = 0;
        jump_.deleteBackward(wordMod);
        return changed();
    case WXK_DELETE:
    case WXK_NUMPAD_DELETE:
        jump_.deleteForward();
        return changed();
    default: break;
    }
    if (cmd) {
        switch (code) {
        case 'A': editCommand(wxID_SELECTALL); return;
        case 'V': editCommand(wxID_PASTE); return;
        case 'C': editCommand(wxID_COPY); return;
        case 'X': editCommand(wxID_CUT); return;
        default: e.Skip(); return; // menu shortcuts
        }
    }
    switch (code) {
    case WXK_RETURN:
    case WXK_NUMPAD_ENTER: {
        wxString t = jump_.text;
        closeJumpPanel();
        if (!t.Strip(wxString::both).empty()) jump(t);
        return;
    }
    case WXK_TAB: return;
    default:
        // Characters arrive as wxEVT_CHAR on the canvas (as typed, with the keyboard layout applied).
        e.DoAllowNextEvent();
        e.Skip();
        return;
    }
}

void PlayerFrame::editCommand(int id) {
    if (jumpOpen_ && jump_.focused) {
        switch (id) {
        case wxID_SELECTALL: jump_.selectAll(); break;
        case wxID_COPY:
        case wxID_CUT:
            if (jump_.hasSelection()) {
                setClipboardText(jump_.selectedText());
                if (id == wxID_CUT) jump_.insert("");
            } else {
                wxBell();
            }
            break;
        case wxID_PASTE: {
            wxString s = clipboardText();
            s.Replace("\r", "");
            s.Replace("\n", "");
            s.Trim().Trim(false);
            jump_.insert(s);
            break;
        }
        default: break;
        }
        jump_.caretOn = true;
        jump_.setNeedsRender();
        canvas_->refresh();
        return;
    }
    if (id == wxID_COPY) copyFrameImage();
    else wxBell();
}

// MARK: Changed frames (animation on twos / threes)

void PlayerFrame::stepToChange(int dir, bool isRepeat) {
    if (!engine_) return;
    if (playing_) pause();
    // Held key: wait for the previous move to reach the screen.
    if (isRepeat && (displayed_ != focus_ || changeSearch_)) return;
    const FrameSignature *ref = currentFrame_ && displayed_ == currentFrame_->index ? currentFrame_->signature() : nullptr;
    if (changeSearch_ || !displayed_ || !ref) {
        step(dir, isRepeat); // nothing on screen to compare with (undecodable frame)
        return;
    }
    int d = *displayed_;
    if (dir < 0 && d == 0) {
        wxBell();
        return;
    }
    ChangeSearch s{dir, std::nullopt, d, d + dir, now()};
    if (dir > 0) s.reference = *ref;
    changeSearch_ = s;
    continueChangeSearch();
}

void PlayerFrame::continueChangeSearch() {
    if (!changeSearch_ || !engine_ || !index()) return;
    ChangeSearch s = *changeSearch_;
    const MediaIndex &idx = *index();
    int checked = 0;
    while (s.next >= 0 && s.next < idx.count()) {
        FramePtr f = engine_->frame(s.next);
        if (!f) {
            if (engine_->isMissing(s.next)) {
                s.next += s.dir;
                continue;
            }
            changeSearch_ = s;
            engine_->setFocus(s.next, s.dir, false);
            if (now() - s.started > 0.3)
                showOsd(utf8("Looking for a change…"), wxString::Format("%d frames checked", std::abs(s.next - s.origin)));
            return;
        }
        const FrameSignature *sig = f->signature();
        if (!sig) {
            s.next += s.dir;
            continue;
        }
        if (!s.reference) {
            // Backward: the frame before the origin defines the picture whose start we look for.
            s.reference = *sig;
            s.next -= 1;
            continue;
        }
        if (!sig->isSamePicture(*s.reference)) {
            // Forward: this frame starts the next picture. Backward: the one after it starts ours.
            finishChangeSearch(s.dir > 0 ? s.next : s.next + 1, s);
            return;
        }
        s.next += s.dir;
        if (++checked >= 120) {
            // Long held shot: let the UI breathe, then go on.
            changeSearch_ = s;
            CallAfter([this] { continueChangeSearch(); });
            return;
        }
    }
    if (s.dir > 0 && indexing_) {
        // The end of the part indexed so far: go on when the index has grown.
        changeSearch_ = s;
        return;
    }
    // Reached the start / end of the file.
    if (s.dir < 0) {
        finishChangeSearch(0, s);
        return;
    }
    int last = idx.count() - 1;
    if (last == s.origin) {
        changeSearch_.reset();
        wxBell();
        return;
    }
    finishChangeSearch(last, s);
}

void PlayerFrame::finishChangeSearch(int i, const ChangeSearch &s) {
    changeSearch_.reset();
    int n = std::abs(i - s.origin);
    if (s.dir > 0) {
        if (n > 1) announceNote_ = n == 2 ? wxString("1 identical frame skipped") : wxString::Format("%d identical frames skipped", n - 1);
    } else if (n > 1) {
        announceNote_ = wxString::Format("start of the previous picture, %d frames back", n);
    }
    go(i, s.dir);
}

wxString PlayerFrame::pictureText(int i, const FramePtr &f) {
    const FrameSignature *sig = f ? f->signature() : nullptr;
    if (!engine_ || !sig) return dash();
    FramePtr pf = i > 0 ? engine_->frame(i - 1) : nullptr;
    const FrameSignature *prev = pf ? pf->signature() : nullptr;
    if (!prev) return i == 0 ? wxString("first frame") : dash();
    float d = sig->difference(*prev);
    if (d > FrameSignature::threshold) return wxString::Format(utf8("new picture  (Δ %.1f)"), d);
    // Count how long this picture has been held (decoded frames only).
    int held = 2;
    while (held < 24 && i - held >= 0) {
        FramePtr p = engine_->frame(i - held);
        const FrameSignature *ps = p ? p->signature() : nullptr;
        if (!ps || !sig->isSamePicture(*ps)) break;
        held++;
    }
    return wxString::Format("same as previous  (%s%s of the drawing)", ordinalFrame(held), held == 24 ? "+" : "");
}

// MARK: Playback

void PlayerFrame::playPause() {
    if (playing_) pause();
    else play(speed_);
}

void PlayerFrame::playForward() {
    if (playing_ && rate_ > 0) setRate(std::min(rate_ * 2, 16.0));
    else play(speed_);
}

void PlayerFrame::playBackward() {
    if (playing_ && rate_ < 0) setRate(std::max(rate_ * 2, -16.0));
    else play(-speed_);
}

void PlayerFrame::pausePlayback() { pause(); }

void PlayerFrame::play(double r) {
    const MediaIndex *idx = index();
    if (!idx || !engine_) return;
    changeSearch_.reset();
    if (r > 0 && focus_ >= idx->count() - 1 && !indexing_) go(0, 1, false);
    if (r < 0 && focus_ <= 0) return;
    rate_ = r;
    playing_ = true;
    playOrigin_ = focus_;
    cancelWaitingIndicator();
    canvas_->setDimmed(false);
    hideCenterBox();
    // Start the clock at the requested frame (not the one on screen, which may be stale after a jump),
    // so that frame is shown for a full frame duration in either direction.
    anchorHost_ = now();
    anchorMedia_ = r > 0 ? idx->time(focus_) + 1e-6 : idx->time(focus_) + idx->duration(focus_) - 1e-6;
    engine_->setFocus(focus_, r > 0 ? 1 : -1, true, std::fabs(r));
    ticker_.start([this] { tick(); }, std::chrono::microseconds(4000));
    osc_.playing = true;
    osc_.speed = r;
    osc_.setNeedsRender();
    canvas_->refresh();
    updateStatus();
    syncAudio();
    updateMenuState();
}

void PlayerFrame::pause() {
    if (!playing_ || !engine_) return;
    playing_ = false;
    if (audio_) {
        audio_->stop();
        audioIdleTimer_.StartOnce(120000);
    }
    audioHolding_ = false;
    ticker_.stop();
    if (displayed_) focus_ = *displayed_;
    engine_->setFocus(focus_, direction_, false);
    announceNext_ = true;
    refreshDisplay();
    osc_.playing = false;
    osc_.speed = speed_;
    osc_.setNeedsRender();
    canvas_->refresh();
    updateStatus();
    updateMenuState();
}

void PlayerFrame::setRate(double r) {
    const MediaIndex *idx = index();
    if (!idx || !engine_) return;
    rate_ = r;
    anchorHost_ = now();
    int f = displayed_ ? *displayed_ : focus_;
    anchorMedia_ = idx->time(f) + idx->duration(f) / 2;
    engine_->setFocus(focus_, r > 0 ? 1 : -1, true, std::fabs(r));
    osc_.speed = r;
    osc_.setNeedsRender();
    canvas_->refresh();
    updateStatus();
    syncAudio();
}

void PlayerFrame::changeSpeed(double s) {
    speed_ = s;
    if (playing_) setRate(rate_ > 0 ? s : -s);
    else {
        osc_.speed = s;
        osc_.setNeedsRender();
        canvas_->refresh();
    }
    showOsd(wxString::Format(utf8("Speed: %g×"), s));
}

void PlayerFrame::speedUp() {
    const auto &v = Settings::speeds();
    double next = v.back();
    for (double x : v)
        if (x > speed_ + 1e-9) {
            next = x;
            break;
        }
    changeSpeed(next);
}

void PlayerFrame::speedDown() {
    const auto &v = Settings::speeds();
    double next = v.front();
    for (double x : v)
        if (x < speed_ - 1e-9) next = x;
    changeSpeed(next);
}

void PlayerFrame::doubleSpeed() { changeSpeed(std::min(speed_ * 2, 16.0)); }
void PlayerFrame::halfSpeed() { changeSpeed(std::max(speed_ / 2, 0.0625)); }

void PlayerFrame::tick() {
    const MediaIndex *idx = index();
    if (!playing_ || !idx || !engine_) return;
    double t0 = now();
    double t = anchorMedia_ + (t0 - anchorHost_) * rate_;
    int target = idx->frameIndexAtTime(t);
    bool atEnd = false, waitIndex = false;
    if (rate_ > 0 && !idx->coversTime(t)) {
        // Playback caught up with the indexing: wait on the last indexed frame.
        target = idx->count() - 1;
        waitIndex = true;
    } else if (rate_ > 0 && target >= idx->count() - 1 && idx->complete) {
        target = idx->count() - 1;
        atEnd = true;
    }
    if (rate_ < 0 && (t <= 0 || target <= 0)) {
        target = 0;
        atEnd = true;
    }
    int dir = rate_ > 0 ? 1 : -1;
    if (target != focus_) {
        focus_ = target;
        direction_ = dir;
        engine_->setFocus(target, dir, true, std::fabs(rate_));
    }
    if (FramePtr f = engine_->frame(target)) {
        if (displayed_ != target) showFrame(f);
        if (atEnd) {
            pause();
            return;
        }
        if (waitIndex) {
            anchorMedia_ = idx->time(target) + idx->duration(target) / 2;
            anchorHost_ = t0;
            if (audio_ && audio_->isActive()) {
                audio_->stop();
                audioHolding_ = true;
            }
            return;
        }
        if (audioHolding_) {
            // The picture is moving again: bring the sound back at its position.
            audioHolding_ = false;
            syncAudio();
        }
    } else if (engine_->isMissing(target)) {
        if (atEnd) pause();
    } else {
        // Decoder is behind: show the newest frame on the way and hold the clock there, so playback
        // slows down instead of skipping frames.
        int hold = target;
        if (displayed_) {
            int d = *displayed_;
            bool onTheWay = dir > 0 ? (d < target && d >= playOrigin_) : (d > target && d <= playOrigin_);
            if (onTheWay) {
                if (FramePtr f = engine_->nearestCached(d, target); f && f->index != d) showFrame(f);
                hold = displayed_ ? *displayed_ : target;
            }
        }
        anchorMedia_ = idx->time(hold) + idx->duration(hold) / 2;
        anchorHost_ = t0;
        if (audio_ && audio_->isActive()) {
            audio_->stop();
            audioHolding_ = true;
        }
    }
}

// MARK: Information display

wxString PlayerFrame::typeText(const FramePtr &f, bool key) const {
    return (f ? wxString(wxUniChar(f->pictType)) : dash()) + (key ? utf8(" · KEY") : wxString());
}

void PlayerFrame::announceFrame(int i, const FramePtr &f) {
    const MediaIndex *idx = index();
    if (!idx) return;
    bool key = idx->frames[size_t(i)].isKey;
    wxString sub = formatTime(idx->time(i)) + "   " + typeText(f, key);
    if (!announceNote_.empty()) {
        sub += utf8("   ·  ") + announceNote_;
        announceNote_.clear();
    }
    if (indexing_) showOsd(wxString::Format(utf8("%d / …"), i + base()), sub);
    else
        showOsd(wxString::Format("%d / %d", i + base(), idx->count()), sub,
                idx->count() > 1 ? double(i) / double(idx->count() - 1) : 1);
}

void PlayerFrame::updateOscLabels(int i) {
    const MediaIndex *idx = index();
    if (!idx) return;
    Settings &st = Settings::shared();
    wxString l, r;
    if (st.oscShowsTime()) {
        double t = idx->time(i);
        l = formatTime(t);
        r = st.oscShowsRemaining() ? "-" + formatTime(idx->totalDuration() - t) : formatTime(idx->totalDuration());
    } else {
        l = wxString::Format("%d", i + base());
        r = st.oscShowsRemaining() ? wxString::Format("-%d", idx->count() - 1 - i) : wxString::Format("%d", idx->count());
    }
    if (indexing_) r = utf8("…"); // the total is not known yet
    if (l != osc_.leftLabel || r != osc_.rightLabel) {
        osc_.leftLabel = l;
        osc_.rightLabel = r;
        osc_.setNeedsRender();
        canvas_->refresh();
    }
}

void PlayerFrame::updateFrameInfo(int i, const FramePtr &f) {
    const MediaIndex *idx = index();
    if (!idx) return;
    updateOscLabels(i);
    if (!sidebarVisible_) return; // filled when the sidebar opens
    const FrameEntry &e = idx->frames[size_t(i)];
    sidebar_->setFrame(wxString::Format("%d", i + base()),
                       indexing_ ? utf8("indexing…") : wxString::Format("%d frames", idx->count()));
    sidebar_->set("Time", formatTime(idx->time(i)));
    sidebar_->set("Type", typeText(f, e.isKey) + (f && f->isCorrupt ? utf8(" · CORRUPT") : wxString()));
    sidebar_->set("Picture", !playing_ ? pictureText(i, f) : dash());
    sidebar_->set("PTS", wxString::Format("%lld  (%.6f s)", (long long)e.pts, idx->ptsSeconds(i)));
    sidebar_->set("Duration", wxString::Format("%.3f ms", idx->duration(i) * 1000));
    sidebar_->set("Packet", wxString::Format("%d B", int(e.size)) +
                                (e.pos >= 0 ? wxString::Format("  @ %lld", (long long)e.pos) : wxString()));
}

void PlayerFrame::updatePixelInfo() {
    if (!sidebarVisible_) return;
    if (!pointerPixel_) {
        sidebar_->set("Position", dash());
        sidebar_->set("Value", dash());
        return;
    }
    wxPoint p = *pointerPixel_;
    sidebar_->set("Position", wxString::Format("x %d,  y %d", p.x, p.y));
    wxString v = dash();
    if (currentFrame_ && displayed_ == currentFrame_->index) {
        if (auto s = PixelProbe::sample(*currentFrame_->image, p.x, p.y)) {
            if (s->ycbcr) v = wxString::Format("Y %d  Cb %d  Cr %d  (%d-bit)", s->y, s->cb, s->cr, s->bits);
            else v = wxString::Format("R %d  G %d  B %d", s->r, s->g, s->b);
        }
    }
    sidebar_->set("Value", v);
}

void PlayerFrame::updateZoomInfo() { sidebar_->setZoom(canvas_->isFit(), canvas_->effectiveScale()); }

void PlayerFrame::announceZoom() {
    int pct = int(std::lround(canvas_->effectiveScale() * 100));
    showOsd(canvas_->isFit() ? wxString::Format("Zoom: Fit (%d%%)", pct) : wxString::Format("Zoom: %d%%", pct));
}

void PlayerFrame::applyZoom(int z) {
    if (z == 0) canvas_->setZoomFit();
    else canvas_->setZoomScale(z);
    announceZoom();
}

static std::optional<wxPoint2DDouble> pointerInCanvas(VideoCanvas *c) {
    wxWindow *w = c->widget();
    wxPoint p = w->ScreenToClient(wxGetMousePosition());
    if (!wxRect(w->GetClientSize()).Contains(p)) return std::nullopt;
    wxPoint pp = w->ToPhys(p);
    double k = c->dipScale();
    return wxPoint2DDouble(pp.x / k, pp.y / k);
}

// The + / − keys zoom around the pointer; the menu items (⌘+ / ⌘−) around the centre.
void PlayerFrame::zoomIn() {
    canvas_->zoomIn(handlingKey_ ? pointerInCanvas(canvas_.get()) : std::nullopt);
    announceZoom();
}

void PlayerFrame::zoomOut() {
    canvas_->zoomOut(handlingKey_ ? pointerInCanvas(canvas_.get()) : std::nullopt);
    announceZoom();
}

void PlayerFrame::fillFileInfo() {
    if (!source_) return;
    const StreamInfo &i = source_->info;
    const MediaIndex &idx = *source_->index;
    sidebar_->set("Name", fileNameOf(path_));
    sidebar_->set("Container", W(i.formatName));
    sidebar_->set("Codec", W(i.codecName) + utf8(" — ") + W(i.codecLongName));
    sidebar_->set("Pixels", W(i.pixelFormat));
    wxString color = W(i.colorDescription);
    sidebar_->set("Color", color.StartsWith("-/-/-") ? wxString::Format("untagged (%s range)", color.Mid(6)) : color);
    sidebar_->set("Size", wxString::Format(utf8("%d × %d"), i.width, i.height) +
                              (i.sampleAspect != 1 ? wxString::Format("  (SAR %.3f)", i.sampleAspect) : wxString()));
    sidebar_->set("Rate", i.frameRate ? wxString::Format("%.3f fps", *i.frameRate) : dash());
    if (indexing_) {
        sidebar_->set("Frames", indexingText());
        sidebar_->set("Keyframes", dash());
    } else {
        sidebar_->set("Frames", wxString::Format("%d   (%s)", idx.count(), formatTime(idx.totalDuration())));
        sidebar_->set("Keyframes", wxString::Format("%d   (GOP avg %.0f, max %d)", int(idx.keyframes.size()),
                                                    idx.gopStats().average, idx.gopStats().maximum));
    }
    sidebar_->set("Bitrate", i.bitRate > 0 ? wxString::Format("%.2f Mb/s", double(i.bitRate) / 1e6) : dash());
    sidebar_->set("File size", bytesString(i.fileSize));
    sidebar_->set("Decoder", W(i.decoderDescription) + "  ·  " + canvas_->rendererDescription());
    sidebar_->set("Audio", audioStreams_.empty()    ? wxString("none")
                           : audioSelection_ >= 0 ? audioTitle(audioStreams_[size_t(audioSelection_)])
                                                  : wxString("off"));
    updateAudioDelayInfo();
}

void PlayerFrame::updateStatus() {
    if (!engine_) return;
    EngineSnapshot snap = engine_->snapshot();
    if (osc_.cachedRanges != snap.cachedRanges) {
        osc_.cachedRanges = snap.cachedRanges;
        osc_.setNeedsRender();
        canvas_->refresh();
    }
    if (!sidebarVisible_) return;
    sidebar_->set("Decoded", wxString::Format("%d frames in %d range%s", snap.cachedFrames, int(snap.cachedRanges.size()),
                                              snap.cachedRanges.size() == 1 ? "" : "s"));
    sidebar_->set("Memory", bytesString(snap.cachedBytes, true) + " / " + bytesString(snap.budgetBytes, true));
    sidebar_->set("Undecodable", wxString::Format("%d", snap.missingFrames));
}

void PlayerFrame::settingsChanged() {
    setOsdPinned(Settings::shared().pinOSD());
    CacheBudget::shared().apply();
    updateSubtitle();
    updateVolumeUI();
    if (displayed_) updateFrameInfo(*displayed_, currentFrame_);
    updateMenuState();
    // "Hide controls" takes effect now: "never" brings them back, a new delay restarts the countdown.
    if (Settings::shared().controlsHideDelay() <= 0) {
        hideTimer_.Stop();
        setControlsVisible(true);
    } else {
        restartHideTimer();
    }
}

wxString PlayerFrame::frameInfoText() const {
    const MediaIndex *idx = index();
    if (!idx || !displayed_) return {};
    int d = *displayed_;
    const FrameEntry &e = idx->frames[size_t(d)];
    wxString total = indexing_ ? utf8("…") : wxString::Format("%d", idx->count());
    wxString s = wxString::Format("%s  frame %d / %s  %s  pts %lld", fileNameOf(path_), d + base(), total,
                                  formatTime(idx->time(d)), (long long)e.pts);
    if (currentFrame_ && currentFrame_->index == d) s += wxString::Format("  %c", currentFrame_->pictType);
    if (e.isKey) s += " KEY";
    return s;
}

void PlayerFrame::copyFrameInfo() {
    wxString s = frameInfoText();
    if (s.empty()) return;
    setClipboardText(s);
    showOsd("Frame info copied");
}

void PlayerFrame::copyFrameImage() {
    if (!currentFrame_ || displayed_ != currentFrame_->index) {
        wxBell();
        return;
    }
    const VDImage &img = *currentFrame_->image;
    RGBImage rgb = frameToRGB(img, source_->info.sampleAspect, img.bits > 8);
    if (platform::copyImageToClipboard(rgb)) showOsd(wxString::Format("Frame %d copied", *displayed_ + base()));
    else wxBell();
}

void PlayerFrame::exportFrame() {
    if (!currentFrame_ || displayed_ != currentFrame_->index) {
        wxBell();
        return;
    }
    FramePtr frame = currentFrame_;
    int number = *displayed_ + base();
    wxFileName fn(path_);
    wxString name = wxString::Format("%s_frame%d.png", fn.GetName(), number);
    wxFileDialog dlg(this, "Save Frame as PNG", fn.GetPath(), name, "PNG image (*.png)|*.png",
                     wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
    if (dlg.ShowModal() != wxID_OK) return;
    wxString dest = dlg.GetPath();
    const VDImage &img = *frame->image;
    RGBImage rgb = frameToRGB(img, source_->info.sampleAspect, img.bits > 8);
    std::string error;
    if (writeFile(U(dest), encodePNG(rgb), &error)) showOsd("Saved " + fileNameOf(dest));
    else wxMessageBox("Could not save " + dest + "\n" + W(error), "TPlayer", wxOK | wxICON_WARNING, this);
}

// MARK: Window

void PlayerFrame::toggleFullScreen() {
    ShowFullScreen(!IsFullScreen(), wxFULLSCREEN_ALL);
    CallAfter([this] { onFullScreenChanged(); });
}

void PlayerFrame::onFullScreenChanged() {
    bool fs = IsFullScreen();
    if (fs == lastFullScreen_ && osc_.fullScreen == fs) return;
    lastFullScreen_ = fs;
    osc_.fullScreen = fs;
    osc_.setNeedsRender();
    if (!fs && cursorHidden_) {
        canvas_->widget()->SetCursor(wxNullCursor);
        cursorHidden_ = false;
    }
    if (!fs) syncTitlebar();
    updateAspectLock();
    layoutOverlays();
    updateMenuState();
}

void PlayerFrame::toggleFloatOnTop() {
    SetWindowStyleFlag(GetWindowStyleFlag() ^ wxSTAY_ON_TOP);
    updateMenuState();
}

void PlayerFrame::resizeWindow(std::optional<double> videoScale) {
    if (!source_) return;
    const StreamInfo &info = source_->info;
    if (info.width <= 0 || info.height <= 0) return;
    if (IsFullScreen()) {
        // The window cannot change size: scale the picture instead.
        if (videoScale) canvas_->setZoomScale(*videoScale);
        else canvas_->setZoomFit();
        announceWindowSize(videoScale);
        return;
    }
    if (IsMaximized()) Maximize(false);
    // Physical pixels per window unit (points on macOS).
    const double bs = canvas_->widget()->ToPhys(wxSize(1000, 1000)).x / 1000.0;
    const double vw = info.width * info.sampleAspect, vh = info.height;
    wxRect vf = wxDisplay(this).GetClientArea();
    wxSize chrome = GetSize() - GetClientSize();
    const int side = sidebarVisible_ ? sidebar_->FromDIP(InfoSidebar::kWidth) : 0;
    double maxW = vf.width - chrome.x - side, maxH = vf.height - chrome.y;
    double ww, wh;
    if (videoScale) {
        ww = vw * *videoScale / bs;
        wh = vh * *videoScale / bs;
    } else {
        double k = std::min(maxW / vw, maxH / vh);
        ww = vw * k;
        wh = vh * k;
    }
    // Fit the screen (keeping the aspect ratio), then honour the minimum window size.
    double cap = std::min({1.0, maxW / ww, maxH / wh});
    ww *= cap;
    wh *= cap;
    wxSize minSize = FromDIP(wxSize(320, 180));
    if (ww < minSize.x || wh < minSize.y) {
        double up = std::max(minSize.x / ww, minSize.y / wh);
        ww *= up;
        wh *= up;
    }
    wxRect old = GetRect();
    wxSize content(int(std::lround(ww)) + side, int(std::lround(wh)));
    wxSize frame = content + chrome;
    wxPoint center = videoScale ? wxPoint(old.x + old.width / 2, old.y + old.height / 2)
                                : wxPoint(vf.x + vf.width / 2, vf.y + vf.height / 2);
    wxPoint origin(center.x - frame.x / 2, center.y - frame.y / 2);
    origin.x = std::clamp(origin.x, vf.x, std::max(vf.x, vf.GetRight() + 1 - frame.x));
    origin.y = std::clamp(origin.y, vf.y, std::max(vf.y, vf.GetBottom() + 1 - frame.y));
    platform::setWindowFrame(this, wxRect(origin, frame), true); // animated on macOS
    // IINA: the picture fills the window and follows later resizes.
    canvas_->setZoomFit();
    announceWindowSize(videoScale);
}

void PlayerFrame::announceWindowSize(std::optional<double> scale) {
    sizeOsdScale_ = scale;
    sizeOsdTimer_.StartOnce(60);
}

void PlayerFrame::toggleSidebar() {
    sidebarVisible_ = !sidebarVisible_;
    osc_.sidebarVisible = sidebarVisible_;
    osc_.setNeedsRender();
    if (sidebarVisible_) {
        sideHolder_->Show();
        fillFileInfo();
        updateSubtitleInfo();
        updateZoomInfo();
        updateStatus();
        if (displayed_) updateFrameInfo(*displayed_, currentFrame_);
        updatePixelInfo();
    } else {
        canvas_->widget()->SetFocus();
    }
    sidebarAnimFrom_ = sidebarShown_;
    sidebarAnimStart_ = now();
    sidebarTimer_.Start(15);
    updateAspectLock();
    updateMenuState();
}

void PlayerFrame::animateSidebar() {
    double t = std::clamp((now() - sidebarAnimStart_) / 0.2, 0.0, 1.0);
    double e = 1 - std::pow(1 - t, 3); // ease out
    double target = sidebarVisible_ ? 1 : 0;
    sidebarShown_ = sidebarAnimFrom_ + (target - sidebarAnimFrom_) * e;
    if (t >= 1) {
        sidebarShown_ = target;
        sidebarTimer_.Stop();
        if (!sidebarVisible_) sideHolder_->Hide();
    }
    sideHolder_->SetMinSize(wxSize(int(std::lround(sidebar_->FromDIP(InfoSidebar::kWidth) * sidebarShown_)), -1));
    root_->Layout();
}

void PlayerFrame::togglePinOSD() {
    Settings::shared().setPinOSD(!Settings::shared().pinOSD());
    setOsdPinned(Settings::shared().pinOSD());
    if (displayed_) announceFrame(*displayed_, currentFrame_);
    updateMenuState();
}

void PlayerFrame::onClose(wxCloseEvent &e) {
#if wxCHECK_VERSION(3, 3, 0)
    // wxWidgets 3.3's default handler refuses the close while an app-modal dialog is up: find that
    // out first, so that a window which stays open keeps its engine.
    if (e.CanVeto() && wxModalDialogHook::GetOpenCount() > 0) {
        e.Veto();
        return;
    }
#endif
    teardown();
    App::get().playerClosed(this);
    e.Skip(); // destroys the window
}

void PlayerFrame::teardown() {
    if (closing_->exchange(true)) return;
    // Calls already queued (CallAfter, a menu pick) may still arrive: nothing plays any more.
    playing_ = false;
    // Closed during a drag (a key while the button is down): a window must not go with the capture.
    if (wxWindow *w = canvas_ ? canvas_->widget() : nullptr; w && w->HasCapture()) w->ReleaseMouse();
    changeSearch_.reset();
    if (settingsListener_) Settings::shared().removeListener(settingsListener_);
    settingsListener_ = 0;
    ticker_.stop();
    for (wxTimer *t : {&statusTimer_, &hideTimer_, &waitTimer_, &spinTimer_, &audioIdleTimer_, &singleClickTimer_,
                       &osdHideTimer_, &sizeOsdTimer_, &caretTimer_, &sidebarTimer_, &scriptTimer_, &noticeTimer_,
                       &loadingTimer_})
        t->Stop();
    audio_.reset();
    if (engine_) {
        engine_->onUpdate = nullptr;
        CacheBudget::shared().remove(engine_.get());
        engine_->stop();
        engine_.reset();
    }
}

// MARK: Keyboard

void PlayerFrame::onCharHook(wxKeyEvent &e) {
    KeySpec k = commands::fromEvent(e);
    if (k.code == WXK_ESCAPE && k.mods == 0) {
        if (jumpOpen_) {
            closeJumpPanel();
            return;
        }
        if (isEditingText()) {
            canvas_->widget()->SetFocus();
            if (displayed_) updateFrameInfo(*displayed_, currentFrame_);
            return;
        }
        if (IsFullScreen()) {
            toggleFullScreen();
            return;
        }
        e.Skip();
        return;
    }
    if (jumpOpen_ && jump_.focused) {
        jumpKey(e);
        return;
    }
    // Text fields keep their keys; ⌘ / Ctrl shortcuts belong to the menus.
    if (isEditingText() || (k.mods & (wxMOD_CONTROL | wxMOD_RAW_CONTROL))) {
        e.Skip();
        return;
    }
    if (!handleKey(k, isAutoRepeat(e))) e.Skip();
}

/// A key held down: steps never run ahead of the screen.
bool PlayerFrame::isAutoRepeat(const wxKeyEvent &e) {
#if wxCHECK_VERSION(3, 3, 0)
    return e.IsAutoRepeat();
#else
    // wxWidgets 3.2 does not report repeats: the same key again within a repeat interval.
    wxLongLong now = wxGetLocalTimeMillis();
    bool repeat = e.GetKeyCode() == lastKeyCode_ && now - lastKeyTime_ < 120;
    lastKeyCode_ = e.GetKeyCode();
    lastKeyTime_ = now;
    return repeat;
#endif
}

bool PlayerFrame::handleKey(const KeySpec &k, bool repeat) {
    const Command *c = commands::match(k);
    if (!c) return false;
    if (c->tag == "mute" && !hasAudio()) {
        // The menu item is disabled, but the key says why there is no sound.
        if (!repeat) toggleMute();
        return true;
    }
    handlingKey_ = true;
    bool done = commands::run(*c, {this, this}, repeat);
    handlingKey_ = false;
    return done;
}

// MARK: Script (tests)

void PlayerFrame::runScript(std::vector<wxString> lines) {
    if (closing_->load()) return;
    script_ = lines;
    if (!engine_) { // not loaded yet
        scriptTimer_.StartOnce(100);
        return;
    }
    while (!lines.empty()) {
        wxString line = lines.front();
        lines.erase(lines.begin());
        line.Trim().Trim(false);
        if (line.empty() || line.StartsWith("#")) continue;
        wxString cmd = line.BeforeFirst(' '), arg = line.AfterFirst(' ');
        arg.Trim().Trim(false);
        if (cmd == "indexed") { // wait until the whole file is indexed
            if (indexing_) {
                lines.insert(lines.begin(), line);
                script_ = lines;
                scriptTimer_.StartOnce(50);
                return;
            }
            continue;
        }
        if (cmd == "wait") {
            double s = 0;
            arg.ToCDouble(&s);
            script_ = lines;
            scriptTimer_.StartOnce(std::max(1, int(s * 1000)));
            return;
        }
        if (cmd == "key") {
            wxArrayString parts = wxSplit(arg, ' ', 0);
            KeySpec k;
            if (parts.empty() || !commands::parse(parts[0], k)) continue;
            long count = 1;
            if (parts.size() > 1) parts[1].ToLong(&count);
            for (long i = 0; i < count; i++) {
                if (k.code == WXK_ESCAPE && k.mods == 0) {
                    if (jumpOpen_) closeJumpPanel();
                    else if (IsFullScreen()) toggleFullScreen();
                } else if (jumpOpen_ && jump_.focused) {
                    // Editing keys of the jump field, as typed.
                    wxKeyEvent ev(wxEVT_CHAR_HOOK);
                    ev.m_keyCode = k.code;
                    ev.m_shiftDown = (k.mods & wxMOD_SHIFT) != 0;
                    ev.m_altDown = (k.mods & wxMOD_ALT) != 0;
                    ev.m_controlDown = (k.mods & wxMOD_CONTROL) != 0;
                    jumpKey(ev);
                } else if (k.mods & (wxMOD_CONTROL | wxMOD_RAW_CONTROL)) {
                    // A menu shortcut: as the menu would run it.
                    for (const Command &c : commands::table())
                        for (const KeySpec &ck : c.keys)
                            if (commands::normalize(ck) == k) commands::run(c, {this, this}, false);
                } else {
                    handleKey(k, i > 0);
                }
            }
        } else if (cmd == "type") {
            if (jumpOpen_ && jump_.focused) {
                jump_.insert(arg);
                jump_.setNeedsRender();
                canvas_->refresh();
            }
        } else if (cmd == "action") {
            const Command *c = commands::byTitle(arg);
            if (!c && arg == "Pause") c = commands::byTag("play");
            if (!c && arg == "Exit Full Screen") c = commands::byTag("fullscreen");
            if (c) commands::run(*c, {this, this}, false);
            else wxLogMessage("script: no menu item \"%s\"", arg);
        } else if (cmd == "drop") {
            DropTarget d(this);
            wxArrayString files;
            files.Add(arg);
            d.OnDropFiles(0, 0, files);
        } else if (cmd == "resize") {
            long w = 0, h = 0;
            if (arg.BeforeFirst(' ').ToLong(&w) && arg.AfterFirst(' ').ToLong(&h)) SetClientSize(FromDIP(wxSize(int(w), int(h))));
        } else if (cmd == "seekbar") { // seekbar U: a click on the seek bar at U (0...1) of its length
            double u = 0;
            arg.ToCDouble(&u);
            RectD t = osc_.seekTrack();
            const double x = t.x + t.w * u;
            setOscHover(OscOverlay::Part::SeekBar, x);
            scrub(osc_.frameAtX(x), false);
            scrub(osc_.frameAtX(x), true);
        } else if (cmd == "controls") {
            setControlsVisible(true);
            hideTimer_.Stop();
            Settings::shared().setControlsHideDelay(0);
        } else if (cmd == "shortcuts") {
            std::ofstream(U(arg), std::ios::binary) << U(commands::helpText());
        } else if (cmd == "sidebar") {
            std::ofstream(U(arg), std::ios::binary) << U(sidebar_->allText());
        } else if (cmd == "shot") {
            Update();
            canvas_->capture().SaveFile(arg, wxBITMAP_TYPE_PNG);
        } else if (cmd == "raise") {
            Raise();
            platform::activateApp();
        } else if (cmd == "show") {
            // Other windows, for tests: show welcome | settings | encoder PATH | encode OUTPUT
            wxString what = arg.BeforeFirst(' '), rest = arg.AfterFirst(' ');
            if (what == "welcome") App::get().showWelcome();
            else if (what == "settings") App::get().showSettings();
            else if (what == "encoder") App::get().showEncoder({rest});
            else if (what == "encode") App::get().startEncodingForTest(rest);
            platform::activateApp();
        } else if (cmd == "windowshot") {
            // A whole window with title bar and sidebar (macOS screencapture; needs screen recording access).
            // windowshot FILE [TITLE]: this window, or the top-level window with that title.
            wxString file = arg.BeforeFirst(' '), title = arg.AfterFirst(' ');
            wxTopLevelWindow *target = this;
            if (!title.empty())
                for (wxWindow *w : wxTopLevelWindows)
                    if (auto *t = dynamic_cast<wxTopLevelWindow *>(w); t && t->GetTitle() == title) target = t;
            if (target != this) {
                // Clear of whatever sits at the top centre of the screen.
                wxRect area = wxDisplay(wxDisplay::GetFromWindow(this) < 0 ? 0u : unsigned(wxDisplay::GetFromWindow(this))).GetClientArea();
                target->Move(area.x + 10, area.GetBottom() - target->GetSize().y - 10);
                target->Raise();
                wxYield();
                wxMilliSleep(150);
            }
            target->Update();
            wxRect r = target->GetScreenRect();
            arg = file;
#if defined(__WXOSX__)
            wxExecute(wxString::Format("screencapture -x -o -R%d,%d,%d,%d \"%s\"", r.x, r.y, r.width, r.height, arg), wxEXEC_SYNC);
#endif
        } else if (cmd == "state") {
            std::ofstream f(U(arg), std::ios::app | std::ios::binary);
            wxString s = wxString::Format(
                "focus %d displayed %s playing %d rate %g speed %g zoom %.3f fit %d sub %s subdelay %g audiodelay %g", focus_ + base(),
                displayed_ ? wxString::Format("%d", *displayed_ + base()) : wxString("-"), int(playing_), rate_, speed_,
                canvas_->effectiveScale(), int(canvas_->isFit()),
                subtitleTrack_ ? subtitleTitle({subtitleTrack_->source, subtitleTrack_->stream}) : wxString("-"), subtitleDelay_,
                audioDelay_);
            wxSize cs = GetClientSize();
            s += wxString::Format(" client %dx%d fullscreen %d sidebar %d osc %d osd %.2f jump %d volume %.2f muted %d",
                                  cs.x, cs.y, int(IsFullScreen()), int(sidebarVisible_), int(controlsVisible_), osd_.opacity(),
                                  int(jumpOpen_), Settings::shared().volume(), int(Settings::shared().muted()));
            s += wxString::Format(" osdtext \"%s\" osdsub \"%s\" subvisible %d", osd_.text, osd_.sub, int(subtitlesVisible_));
            s += wxString::Format(" indexing %d frames %d notice %.2f \"%s\"", int(indexing_), index()->count(),
                                  notice_.opacity(), notice_.text);
            s += wxString::Format(" indexed %.3f seektip %.2f \"%s\"", osc_.indexedShare, seekTip_.opacity(), seekTip_.text);
            if (jumpOpen_)
                s += wxString::Format(" jumptext \"%s\" caret %d selection %d-%d focused %d", jump_.text, jump_.caret,
                                      jump_.selectionStart(), jump_.selectionEnd(), int(jump_.focused));
            EngineSnapshot es = engine_->snapshot();
            s += wxString::Format(" engine cached %d ranges %d decoded %d seeks %d missing %d unmatched %d busy %d",
                                  es.cachedFrames, int(es.cachedRanges.size()), es.decodedFrames, es.seeks, es.missingFrames,
                                  es.unmatchedFrames, int(es.busy));
            if (audio_)
                s += wxString::Format(" audio-error-ms %.1f latency-ms %.1f", audio_->lastError() * 1000,
                                      audio_->outputLatency() * 1000);
            s += " renderer " + canvas_->rendererDescription();
            f << U(s) << "\n";
        } else if (cmd == "quit") {
            App::get().quitAll();
            return;
        } else {
            wxLogMessage("script: unknown command \"%s\"", cmd);
        }
    }
    script_.clear();
}

// MARK: Audio

void PlayerFrame::attachAudio(std::shared_ptr<AudioDecoder> decoder) {
    audio_.reset();
    audio_ = std::make_unique<AudioPlayer>(std::move(decoder));
    applyVolume();
    audio_->prewarm();
    audioIdleTimer_.StartOnce(120000);
}

void PlayerFrame::pushAudioClock() {
    if (!audio_ || !index()) return;
    // Video clock (seconds from the first frame) -> stream time.
    audio_->setClock(anchorHost_, anchorMedia_ + index()->ptsSeconds(0), rate_, audioDelay_);
}

void PlayerFrame::syncAudio() {
    audioHolding_ = false;
    if (!audio_) return;
    pushAudioClock();
    if (playing_ && rate_ > 0 && rate_ >= AudioPlayer::minRate && rate_ <= AudioPlayer::maxRate) {
        audioIdleTimer_.Stop();
        audio_->start(rate_);
    } else {
        audio_->stop();
        audioIdleTimer_.StartOnce(120000);
    }
}

void PlayerFrame::applyVolume() {
    if (!audio_) return;
    double v = Settings::shared().volume();
    audio_->setVolume(Settings::shared().muted() || App::get().testMode ? 0.0f : float(v * v)); // perceptual curve
}

void PlayerFrame::updateVolumeUI() {
    applyVolume();
    osc_.volume = Settings::shared().volume();
    osc_.muted = Settings::shared().muted();
    osc_.audioAvailable = audio_ != nullptr;
    osc_.setNeedsRender();
    canvas_->refresh();
}

void PlayerFrame::setVolume(double v, bool announce) {
    Settings &st = Settings::shared();
    st.setVolume(std::clamp(v, 0.0, 1.0));
    if (st.muted() && v > 0) st.setMuted(false);
    st.notifyChanged();
    if (announce) showOsd(wxString::Format("Volume: %d%%", int(std::lround(st.volume() * 100))));
}

void PlayerFrame::toggleMute() {
    if (!audio_) {
        showOsd(audioStreams_.empty() ? "No audio track" : "Audio off");
        return;
    }
    Settings &st = Settings::shared();
    st.setMuted(!st.muted());
    st.notifyChanged();
    showOsd(st.muted() ? wxString("Muted") : wxString::Format("Volume: %d%%", int(std::lround(st.volume() * 100))));
}

void PlayerFrame::volumeUp() { setVolume(std::round((Settings::shared().volume() + 0.1) * 10) / 10, true); }
void PlayerFrame::volumeDown() { setVolume(std::round((Settings::shared().volume() - 0.1) * 10) / 10, true); }

wxString PlayerFrame::audioTitle(const AudioStreamInfo &s) const {
    wxString name = s.language.empty() ? wxString::Format("Track %d", s.streamIndex) : languageName(W(s.language));
    if (!s.title.empty()) name += utf8(" – ") + W(s.title);
    return name + " (" + W(s.summary()) + ")";
}

void PlayerFrame::selectAudioTrack(int i) {
    if (i < 0 || i >= int(audioStreams_.size())) {
        ++audioGeneration_;
        audio_.reset();
        audioSelection_ = -1;
        updateVolumeUI();
        fillFileInfo();
        showOsd("Audio: Off");
        updateMenuState();
        return;
    }
    AudioStreamInfo info = audioStreams_[size_t(i)];
    int gen = ++audioGeneration_;
    std::string path = U(path_);
    using R = std::pair<std::shared_ptr<AudioDecoder>, wxString>;
    background<R>(
        [path, info]() -> R {
            try {
                return {std::make_shared<AudioDecoder>(path, info.streamIndex), wxString()};
            } catch (const std::exception &e) {
                return {nullptr, wxString::FromUTF8(e.what())};
            }
        },
        [this, gen, i, info](R r) {
            if (gen != audioGeneration_ || closing_->load()) return;
            if (r.first) {
                audioSelection_ = i;
                attachAudio(r.first);
                syncAudio();
                showOsd("Audio: " + audioTitle(info));
            } else {
                showOsd("Audio: " + r.second);
            }
            updateVolumeUI();
            fillFileInfo();
            updateMenuState();
        });
}

void PlayerFrame::changeAudioDelay(double d) {
    if (!audio_) {
        showOsd(audioStreams_.empty() ? "No audio track" : "Audio off");
        return;
    }
    audioDelay_ = d == 0 ? 0 : std::round((audioDelay_ + d) * 1000) / 1000;
    wxString note = audioDelay_ == 0 ? wxString()
                                     : wxString::Format("Sound %.1f s %s than the picture", std::fabs(audioDelay_),
                                                        audioDelay_ > 0 ? "later" : "earlier");
    showOsd(wxString::Format("Audio delay: %+.1f s", audioDelay_), note);
    // The output aligns itself to the new clock right away (silence inserted or samples dropped).
    pushAudioClock();
    if (audio_->isActive()) syncAudio();
    updateAudioDelayInfo();
    updateMenuState();
}

void PlayerFrame::audioDelayUp() { changeAudioDelay(kAudioDelayStep); }
void PlayerFrame::audioDelayDown() { changeAudioDelay(-kAudioDelayStep); }
void PlayerFrame::audioDelayReset() {
    audioDelay_ = 0;
    changeAudioDelay(0);
}

void PlayerFrame::updateAudioDelayInfo() {
    sidebar_->set("Audio delay", audio_ ? wxString::Format("%+.3f s", audioDelay_) : dash());
}

// MARK: Subtitles

std::vector<PlayerFrame::SubtitleOption> PlayerFrame::subtitleOptions() const {
    std::vector<SubtitleOption> out;
    for (const auto &src : subtitleSources_)
        for (const auto &st : src->streams) out.push_back({src, st});
    return out;
}

void PlayerFrame::setUpSubtitles() {
    if (source_->subtitles) subtitleSources_.push_back(source_->subtitles);
    std::vector<std::string> files;
    if (Settings::shared().autoLoadSubtitles()) files = SubtitleSource::matchingFiles(U(path_));
    if (files.empty()) {
        selectDefaultSubtitle();
        return;
    }
    using R = std::vector<std::shared_ptr<SubtitleSource>>;
    background<R>(
        [files]() {
            R loaded;
            for (const std::string &f : files) {
                try {
                    loaded.push_back(SubtitleSource::load(f));
                } catch (...) {
                }
            }
            return loaded;
        },
        [this](R loaded) {
            if (closing_->load()) return;
            subtitleSources_.insert(subtitleSources_.end(), loaded.begin(), loaded.end());
            selectDefaultSubtitle();
        });
}

bool PlayerFrame::matchesPreferredLanguage(const SubtitleOption &o) const {
    // Language codes / names to look for, from the user's language (e.g. ko, kor, korean, 한국어).
    static const std::set<wxString> langs = [] {
        std::set<wxString> t;
        wxString code = W(userLanguage()).Lower();
        if (code.empty()) return t;
        t.insert(code);
        for (const char *c3 : {"eng", "kor", "jpn", "chi", "zho", "fre", "fra", "ger", "deu", "spa", "ita", "rus", "por",
                               "dut", "nld", "swe", "nor", "dan", "fin", "pol", "tur", "ara", "heb", "hin", "tha", "vie",
                               "ind", "may", "msa", "gre", "ell", "cze", "ces", "hun", "ukr", "rum", "ron"})
            if (languageCode2(c3) == code) t.insert(c3);
        t.insert(languageName(code).Lower());
        if (const wxLanguageInfo *info = wxUILocale::FindLanguageInfo(code)) {
            wxString native = info->DescriptionNative.Lower();
            if (native.Contains(" (")) native = native.BeforeFirst('(').Trim();
            if (!native.empty()) t.insert(native);
        }
        if (code == "ko") {
            t.insert("kr");
            t.insert(utf8("한글"));
            t.insert(utf8("한국어"));
        }
        return t;
    }();
    if (!o.source->file.empty()) {
        // Words of the file name: "movie.ko.srt", "영화.한국어.smi".
        wxString name = W(fileStem(o.source->file)).Lower(), word;
        for (size_t i = 0; i <= name.length(); i++) {
            wxUniChar c = i < name.length() ? name[i] : wxUniChar(' ');
            bool wordChar = c.GetValue() > 127 || (c.IsAscii() && std::isalnum(int(c.GetValue())));
            if (wordChar) {
                word += c;
                continue;
            }
            if (!word.empty() && langs.count(word)) return true;
            word.clear();
        }
        return false;
    }
    return langs.count(W(o.stream.language).Lower()) || langs.count(W(o.stream.title).Lower());
}

void PlayerFrame::selectDefaultSubtitle() {
    // Options that arrive later (subtitle files, the file's own tracks once indexed) never override a
    // track the user picked, nor "Off".
    if (subtitleChosen_) {
        updateSubtitleInfo();
        return;
    }
    // IINA / mpv like: an external file named after the video wins (in the user's language first), then
    // an embedded track flagged default or forced, then one in the user's language.
    auto opts = subtitleOptions();
    std::vector<int> ext, emb;
    for (int i = 0; i < int(opts.size()); i++) (opts[size_t(i)].source->file.empty() ? emb : ext).push_back(i);
    auto first = [&](const std::vector<int> &v, auto pred) {
        for (int i : v)
            if (pred(opts[size_t(i)])) return i;
        return -1;
    };
    int pick = first(ext, [&](const SubtitleOption &o) { return matchesPreferredLanguage(o); });
    if (pick < 0 && !ext.empty()) pick = ext.front();
    if (pick < 0)
        pick = first(emb, [&](const SubtitleOption &o) {
            return (o.stream.isDefault || o.stream.isForced) && matchesPreferredLanguage(o);
        });
    if (pick < 0) pick = first(emb, [&](const SubtitleOption &o) { return o.stream.isDefault || o.stream.isForced; });
    if (pick < 0) pick = first(emb, [&](const SubtitleOption &o) { return matchesPreferredLanguage(o); });
    selectSubtitle(pick, false);
}

wxString PlayerFrame::subtitleTitle(const SubtitleOption &o) const {
    const SubtitleStream &st = o.stream;
    wxString flags;
    if (st.isForced) flags += "forced";
    if (st.isHearingImpaired) flags += flags.empty() ? "SDH" : ", SDH";
    wxString suffix = flags.empty() ? wxString() : " [" + flags + "]";
    if (!o.source->file.empty())
        return W(fileName(o.source->file)) +
               (o.source->streams.size() > 1 ? wxString::Format(" #%d", st.streamIndex) : wxString()) + suffix;
    wxString name = st.language.empty() ? wxString::Format("Track %d", st.streamIndex) : languageName(W(st.language));
    if (!st.title.empty()) name += utf8(" – ") + W(st.title);
    return name + " (" + codecLabel(st.codec) + ")" + suffix;
}

void PlayerFrame::selectSubtitle(int i, bool announce) {
    // Announced picks are the user's (menu, keys, sidebar, a dropped file); the automatic one is silent.
    if (announce) subtitleChosen_ = true;
    int gen = ++subtitleGeneration_;
    auto opts = subtitleOptions();
    subtitleSelection_ = i >= 0 && i < int(opts.size()) ? i : -1;
    subtitleTrack_.reset();
    canvas_->clearSubtitle();
    updateSubtitleInfo();
    updateMenuState();
    if (subtitleSelection_ < 0 || !source_) {
        if (announce) showOsd("Subtitles: Off");
        return;
    }
    SubtitleOption opt = opts[size_t(subtitleSelection_)];
    int w = source_->info.width, h = source_->info.height;
    using R = std::pair<std::shared_ptr<SubtitleTrack>, wxString>;
    background<R>(
        [opt, w, h]() -> R {
            try {
                return {std::make_shared<SubtitleTrack>(opt.source, opt.stream, w, h), wxString()};
            } catch (const std::exception &e) {
                return {nullptr, wxString::FromUTF8(e.what())};
            }
        },
        [this, gen, opt, announce](R r) {
            if (gen != subtitleGeneration_ || closing_->load()) return;
            if (r.first) {
                subtitleTrack_ = r.first;
                subtitleOrigin_ = opt.source->timeOrigin(*source_);
                if (announce)
                    showOsd("Subtitles: " + subtitleTitle(opt), subtitlesVisible_ ? wxString() : utf8("hidden — press V to show"));
                updateSubtitle();
            } else {
                subtitleSelection_ = -1;
                showOsd("Subtitles: " + r.second);
            }
            updateSubtitleInfo();
            updateMenuState();
        });
}

void PlayerFrame::updateSubtitle() {
    const MediaIndex *idx = index();
    if (!idx || !displayed_ || !subtitlesVisible_ || !subtitleTrack_) {
        canvas_->clearSubtitle();
        if (subtitleTrack_) subtitleTrack_->invalidate();
        if (sidebarVisible_) updateSubtitleCue();
        return;
    }
    wxSize c = canvas_->subtitleCanvasSize();
    if (c.x > 0 && c.y > 0) {
        int64_t ms = idx->subtitleMs(*displayed_, subtitleOrigin_, subtitleDelay_);
        auto r = subtitleTrack_->render(ms, c.x, c.y, Settings::shared().subtitleScale());
        if (r.kind == SubtitleTrack::Rendered::Empty) canvas_->clearSubtitle();
        else if (r.kind == SubtitleTrack::Rendered::Image) canvas_->setSubtitle(r);
    }
    if (sidebarVisible_) updateSubtitleCue();
}

void PlayerFrame::updateSubtitleInfo() {
    std::vector<wxString> titles;
    for (const auto &o : subtitleOptions()) titles.push_back(subtitleTitle(o));
    sidebar_->setSubtitleTracks(titles, subtitleSelection_);
    sidebar_->set("Delay", subtitleTrack_ ? wxString::Format("%+.3f s", subtitleDelay_) : dash());
    updateSubtitleCue();
}

void PlayerFrame::updateSubtitleCue() {
    const MediaIndex *idx = index();
    std::optional<SubtitleTrack::Cue> cue;
    if (idx && displayed_ && subtitleTrack_)
        cue = subtitleTrack_->cue(idx->subtitleMs(*displayed_, subtitleOrigin_, subtitleDelay_));
    if (!cue) {
        for (const char *k : {"Cue", "Shown on", "Text"}) sidebar_->set(k, dash());
        return;
    }
    int f0 = idx->firstFrameAtSubtitleMs(cue->startMs, subtitleOrigin_, subtitleDelay_);
    int f1 = idx->firstFrameAtSubtitleMs(cue->endMs, subtitleOrigin_, subtitleDelay_) - 1;
    sidebar_->set("Cue", formatTime(cue->startMs / 1000.0) + utf8(" → ") + formatTime(cue->endMs / 1000.0));
    if (indexing_ && f1 >= idx->count() - 1)
        sidebar_->set("Shown on", f0 < idx->count() ? wxString::Format(utf8("frames %d – …"), f0 + base()) : dash());
    else
        sidebar_->set("Shown on", wxString::Format(utf8("frames %d – %d  (%d)"), f0 + base(), f1 + base(), f1 - f0 + 1));
    sidebar_->set("Text", cue->text.empty() ? wxString("(picture)") : W(cue->text));
}

void PlayerFrame::loadSubtitleFile(const wxString &file) {
    if (!source_) {
        wxBell();
        return;
    }
    std::string canonical = canonicalPath(U(file));
    auto opts = subtitleOptions();
    for (int i = 0; i < int(opts.size()); i++)
        if (!opts[size_t(i)].source->file.empty() && canonicalPath(opts[size_t(i)].source->file) == canonical) {
            selectSubtitle(i);
            return;
        }
    std::string path = U(file);
    using R = std::pair<std::shared_ptr<SubtitleSource>, wxString>;
    background<R>(
        [path]() -> R {
            try {
                return {SubtitleSource::load(path), wxString()};
            } catch (const std::exception &e) {
                return {nullptr, wxString::FromUTF8(e.what())};
            }
        },
        [this](R r) {
            if (closing_->load()) return;
            if (r.first) {
                int first = int(subtitleOptions().size());
                subtitleSources_.push_back(r.first);
                selectSubtitle(first); // hidden subtitles stay hidden: the message says to press V
            } else if (App::get().testMode) {
                wxLogMessage("TPlayer: %s", r.second);
            } else {
                wxMessageBox(r.second, "TPlayer", wxOK | wxICON_WARNING, this);
            }
        });
}

void PlayerFrame::changeSubtitleDelay(double d) {
    if (!subtitleTrack_) {
        showOsd("No subtitles");
        return;
    }
    subtitleDelay_ = d == 0 ? 0 : std::round((subtitleDelay_ + d) * 1000) / 1000;
    wxString note = subtitleDelay_ == 0 ? wxString()
                                        : wxString::Format("Subtitles %.1f s %s than the picture", std::fabs(subtitleDelay_),
                                                           subtitleDelay_ > 0 ? "later" : "earlier");
    showOsd(wxString::Format("Subtitle delay: %+.1f s", subtitleDelay_), note);
    updateSubtitleInfo();
    updateSubtitle();
    updateMenuState();
}

void PlayerFrame::subtitleStep(int dir) {
    const MediaIndex *idx = index();
    if (!subtitleTrack_ || !idx) {
        wxBell();
        return;
    }
    int64_t ms = idx->subtitleMs(focus_, subtitleOrigin_, subtitleDelay_);
    // A cue shorter than a frame may start on the current frame: keep looking.
    for (int k = 0; k < 8; k++) {
        auto s = subtitleTrack_->step(ms, dir);
        if (!s) break;
        int f = idx->firstFrameAtSubtitleMs(*s, subtitleOrigin_, subtitleDelay_);
        if (f < idx->count() && f != focus_) {
            if (playing_) pause();
            go(f, dir);
            return;
        }
        if (notIndexedYet(f)) return;
        ms = dir > 0 ? *s : *s - 1;
    }
    wxBell();
}

void PlayerFrame::toggleSubtitles() {
    subtitlesVisible_ = !subtitlesVisible_;
    updateSubtitle();
    showOsd(subtitlesVisible_ ? "Subtitles shown" : "Subtitles hidden");
    updateMenuState();
}

void PlayerFrame::nextSubtitleTrack() {
    int n = int(subtitleOptions().size());
    if (n == 0) {
        showOsd("No subtitles");
        return;
    }
    // Off -> 0 -> 1 -> ... -> Off
    int next = subtitleSelection_ < 0 ? 0 : (subtitleSelection_ + 1 < n ? subtitleSelection_ + 1 : -1);
    if (!subtitlesVisible_ && next >= 0) subtitlesVisible_ = true;
    selectSubtitle(next);
}

void PlayerFrame::loadSubtitles() {
    if (!source_) return;
    wxString pats;
    for (const std::string &e : SubtitleSource::fileExtensions()) {
        if (!pats.empty()) pats += ";";
        pats += "*." + W(e);
    }
    wxFileName fn(path_);
    wxFileDialog dlg(this, "Choose a subtitle file for " + fn.GetFullName(), fn.GetPath(), "",
                     "Subtitles (" + pats + ")|" + pats + "|All files|*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) loadSubtitleFile(dlg.GetPath());
}

void PlayerFrame::subtitleDelayUp() { changeSubtitleDelay(kSubtitleDelayStep); }
void PlayerFrame::subtitleDelayDown() { changeSubtitleDelay(-kSubtitleDelayStep); }
void PlayerFrame::subtitleDelayReset() {
    subtitleDelay_ = 0;
    changeSubtitleDelay(0);
}

void PlayerFrame::changeSubtitleScale(double v) {
    Settings &st = Settings::shared();
    st.setSubtitleScale(std::round(v * 100) / 100);
    st.notifyChanged();
    showOsd(wxString::Format("Subtitle size: %d%%", int(std::lround(st.subtitleScale() * 100))));
}

void PlayerFrame::subtitleLarger() { changeSubtitleScale(Settings::shared().subtitleScale() + 0.1); }
void PlayerFrame::subtitleSmaller() { changeSubtitleScale(Settings::shared().subtitleScale() - 0.1); }
void PlayerFrame::subtitleSizeReset() { changeSubtitleScale(1); }

} // namespace tp
