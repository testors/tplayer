#include "AppWindows.h"

#include <wx/aboutdlg.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dcclient.h>
#include <wx/dnd.h>
#include <wx/mstream.h>
#include <wx/panel.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/statbmp.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>
#include <wx/vlbox.h>

#include <algorithm>
#include <cmath>

#include "App.h"
#include "Commands.h"
#include "Platform.h"
#include "Settings.h"
#include "Theme.h"
#include "Util.h"
#include "WxText.h"

extern "C" {
#include <libavutil/avutil.h>
}

namespace tp {

extern const unsigned char kAppIconPNG[];
extern const unsigned int kAppIconPNGSize;

#ifndef TPLAYER_VERSION
#define TPLAYER_VERSION "dev"
#endif

wxString appVersion() { return TPLAYER_VERSION; }

static const wxImage &iconImage() {
    static wxImage img = [] {
        wxMemoryInputStream in(kAppIconPNG, kAppIconPNGSize);
        wxImage i;
        i.LoadFile(in, wxBITMAP_TYPE_PNG);
        return i;
    }();
    return img;
}

wxBitmapBundle appIcon(int size) {
    const wxImage &img = iconImage();
    if (!img.IsOk()) return {};
    wxVector<wxBitmap> v;
    for (int k : {1, 2})
        v.push_back(wxBitmap(img.Scale(size * k, size * k, wxIMAGE_QUALITY_HIGH)));
    return wxBitmapBundle::FromBitmaps(v);
}

wxIconBundle appIcons() {
    wxIconBundle b;
    const wxImage &img = iconImage();
    if (!img.IsOk()) return b;
    for (int s : {16, 24, 32, 48, 64, 128, 256}) {
        wxIcon ic;
        ic.CopyFromBitmap(wxBitmap(img.Scale(s, s, wxIMAGE_QUALITY_HIGH)));
        b.AddIcon(ic);
    }
    return b;
}

// MARK: Welcome window

namespace {
const wxColour kLeftBackground(38, 38, 41);
const wxColour kRightBackground(30, 30, 33);

/// Videos dropped on the welcome window open in players.
class OpenDropTarget : public wxFileDropTarget {
public:
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString &files) override {
        for (const wxString &f : files) App::get().openFile(f);
        return !files.empty();
    }
};

wxString abbreviateHome(const wxString &path) {
    wxString home = wxGetHomeDir();
    if (!home.empty() && path.StartsWith(home)) return "~" + path.Mid(home.length());
    return path;
}
} // namespace

/// Recent files, two lines each (name, folder).
class RecentList : public wxVListBox {
public:
    explicit RecentList(wxWindow *parent) : wxVListBox(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE) {
        SetBackgroundColour(kRightBackground);
        SetSelectionBackground(theme::accent());
    }
    std::vector<wxString> files;
    void reload(std::vector<wxString> f) {
        files = std::move(f);
        SetItemCount(files.empty() ? 1 : files.size());
        SetSelection(wxNOT_FOUND);
        Refresh();
    }

protected:
    wxCoord OnMeasureItem(size_t) const override { return FromDIP(40); }
    void OnDrawItem(wxDC &dc, const wxRect &rect, size_t n) const override {
        const int x = rect.x + FromDIP(10), w = rect.width - FromDIP(20);
        wxFont nameFont = theme::font(13);
        nameFont.SetWeight(wxFONTWEIGHT_MEDIUM);
        if (files.empty()) {
            dc.SetFont(nameFont);
            dc.SetTextForeground(theme::grey(0.4, kRightBackground.Red()));
            dc.DrawText("No recent files", x, rect.y + (rect.height - dc.GetCharHeight()) / 2);
            return;
        }
        const wxString &f = files[n];
        bool selected = IsSelected(n);
        dc.SetFont(nameFont);
        int nh = dc.GetCharHeight();
        dc.SetTextForeground(*wxWHITE);
        wxString name = wxControl::Ellipsize(fileNameOf(f), dc, wxELLIPSIZE_END, w);
        wxFont pathFont = theme::font(11);
        dc.SetFont(pathFont);
        int ph = dc.GetCharHeight();
        int top = rect.y + (rect.height - nh - ph - FromDIP(1)) / 2;
        dc.SetFont(nameFont);
        dc.DrawText(name, x, top);
        dc.SetFont(pathFont);
        dc.SetTextForeground(selected ? wxColour(225, 235, 255) : theme::grey(0.45, kRightBackground.Red()));
        wxString path = wxControl::Ellipsize(abbreviateHome(W(parentDirectory(U(f)))), dc, wxELLIPSIZE_MIDDLE, w);
        dc.DrawText(path, x, top + nh + FromDIP(1));
    }
};

WelcomeWindow::WelcomeWindow()
    : wxFrame(nullptr, wxID_ANY, "Welcome to TPlayer", wxDefaultPosition, wxDefaultSize,
              wxCAPTION | wxCLOSE_BOX | wxMINIMIZE_BOX | wxSYSTEM_MENU) {
    SetIcons(appIcons());
    platform::setUpWelcomeWindow(this);
    const int top = platform::titlebarOverlayHeight(this);
    auto *root = new wxPanel(this);
    root->SetBackgroundColour(kLeftBackground);
    root->SetDropTarget(new OpenDropTarget());

    // Left: identity and Open
    auto *left = new wxPanel(root);
    left->SetMinSize(FromDIP(wxSize(300, 300)));
    left->SetBackgroundColour(kLeftBackground);
    left->SetDropTarget(new OpenDropTarget());
    auto *ls = new wxBoxSizer(wxVERTICAL);
    auto *icon = new wxStaticBitmap(left, wxID_ANY, appIcon(112));
    auto *name = new wxStaticText(left, wxID_ANY, "TPlayer");
    name->SetFont(theme::font(28, true));
    name->SetForegroundColour(*wxWHITE);
    auto *version = new wxStaticText(left, wxID_ANY, utf8("Frame-accurate player · ") + appVersion());
    version->SetFont(theme::font(12));
    version->SetForegroundColour(theme::grey(0.55, kLeftBackground.Red()));
    auto *open = new wxButton(left, wxID_OPEN, utf8("Open File…"));
    open->SetDefault();
    open->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { App::get().openDialog(this); });
    auto *hint = new wxStaticText(left, wxID_ANY, "or drop a video here");
    hint->SetFont(theme::font(11));
    hint->SetForegroundColour(theme::grey(0.4, kLeftBackground.Red()));
    ls->AddStretchSpacer(1);
    ls->Add(icon, 0, wxALIGN_CENTER_HORIZONTAL);
    ls->AddSpacer(FromDIP(8));
    ls->Add(name, 0, wxALIGN_CENTER_HORIZONTAL);
    ls->AddSpacer(FromDIP(8));
    ls->Add(version, 0, wxALIGN_CENTER_HORIZONTAL);
    ls->AddSpacer(FromDIP(18));
    ls->Add(open, 0, wxALIGN_CENTER_HORIZONTAL);
    ls->AddSpacer(FromDIP(8));
    ls->Add(hint, 0, wxALIGN_CENTER_HORIZONTAL);
    ls->AddStretchSpacer(1);
    left->SetSizer(ls);

    // Right: recent files
    auto *right = new wxPanel(root);
    right->SetBackgroundColour(kRightBackground);
    auto *rs = new wxBoxSizer(wxVERTICAL);
    auto *title = new wxStaticText(right, wxID_ANY, "RECENT FILES");
    title->SetFont(theme::font(11, true));
    title->SetForegroundColour(theme::grey(0.5, kRightBackground.Red()));
    recent_ = new RecentList(right);
    recent_->Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent &) { openSelected(); });
    recent_->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent &e) {
        if ((e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_NUMPAD_ENTER) && recent_->GetSelection() != wxNOT_FOUND)
            openSelected();
        else e.Skip();
    });
    rs->AddSpacer(std::max(FromDIP(38), top + FromDIP(10)));
    rs->Add(title, 0, wxLEFT, FromDIP(18));
    rs->AddSpacer(FromDIP(8));
    rs->Add(recent_, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
    rs->AddSpacer(FromDIP(4));
    right->SetSizer(rs);

    auto *row = new wxBoxSizer(wxHORIZONTAL);
    row->Add(left, 0, wxEXPAND);
    row->Add(right, 1, wxEXPAND);
    root->SetSizer(row);
    SetClientSize(FromDIP(wxSize(660, 360)));
    root->SetSize(GetClientSize());
    root->Layout();
    Centre();
    Bind(wxEVT_CLOSE_WINDOW, [](wxCloseEvent &e) {
        App::get().welcomeClosed();
        e.Skip();
    });
    reload();
}

void WelcomeWindow::reload() { recent_->reload(Settings::shared().recentFiles()); }

void WelcomeWindow::openSelected() {
    int r = recent_->GetSelection();
    if (r < 0 || r >= int(recent_->files.size())) return;
    App::get().openFile(recent_->files[size_t(r)]);
}

// MARK: Settings

SettingsDialog::SettingsDialog(wxWindow *parent)
    : wxDialog(parent, wxID_ANY, "Settings", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE) {
    SetIcons(appIcons());
    auto *grid = new wxFlexGridSizer(2, FromDIP(10), FromDIP(10));
    auto label = [this](const char *s) { return new wxStaticText(this, wxID_ANY, s); };
    auto note = [this](const char *s) {
        auto *l = new wxStaticText(this, wxID_ANY, utf8(s));
        wxFont f = l->GetFont();
        f.SetFractionalPointSize(theme::points(11));
        l->SetFont(f);
        l->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
        return l;
    };
    auto choice = [this](std::vector<wxString> items) {
        wxArrayString a;
        for (auto &s : items) a.Add(s);
        auto *c = new wxChoice(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, a);
        c->Bind(wxEVT_CHOICE, [this, c](wxCommandEvent &) { changed(c); });
        return c;
    };
    auto row = [&](const char *l, wxWindow *w) {
        grid->Add(label(l), 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL);
        grid->Add(w, 0, wxALIGN_CENTER_VERTICAL);
    };
    auto noteRow = [&](const char *s) {
        grid->AddSpacer(0);
        grid->Add(note(s), 0, wxTOP, -FromDIP(6));
    };

    Settings &st = Settings::shared();
    frameBase_ = choice({"0 (like FFmpeg)", "1"});
    cache_ = choice({}); // items: reload()
    click_ = choice({"Play / pause", "Do nothing"});
    scroll_ = choice({"Step frames", "Do nothing"});
    hide_ = choice({});
    playOnOpen_ = choice({"Start playing", "Show the first frame"});
    subAuto_ = choice({"Load files named after the video", "Don't load automatically"});
    std::vector<wxString> sizeTitles;
    for (double v : Settings::subtitleScaleChoices()) sizeTitles.push_back(wxString::Format("%d%%", int(std::lround(v * 100))));
    subSize_ = choice(sizeTitles);

    row("Frame numbers start at:", frameBase_);
    row("Frame cache:", cache_);
    noteRow("Decoded frames kept in memory, shared by open windows.");
    row("Click on video:", click_);
    row("Scroll on video:", scroll_);
    row("Hide controls:", hide_);
    row("When a file opens:", playOnOpen_);
    row("Subtitle files:", subAuto_);
    noteRow("e.g. movie.srt, movie.ko.smi, Subs/… next to movie.mkv");
    row("Subtitle size:", subSize_);
#if defined(__WXMSW__)
    explorer_ = new wxCheckBox(this, wxID_ANY, utf8("Explorer menu \"Encode with TPlayer\" for videos and folders"));
    explorer_->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent &) { platform::setExplorerMenu(explorer_->GetValue()); });
    grid->AddSpacer(0);
    grid->Add(explorer_, 0);
#endif

    auto *outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(grid, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(24));
    outer->AddSpacer(FromDIP(22));
#if !defined(__WXOSX__)
    // macOS settings windows apply changes at once and have no buttons.
    auto *close = new wxButton(this, wxID_CLOSE, "Close");
    close->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { Close(); });
    SetEscapeId(wxID_CLOSE);
    outer->Add(close, 0, wxALIGN_RIGHT | wxRIGHT | wxBOTTOM, FromDIP(16));
#endif
    reload(); // fills the cache and hide choices before the layout measures them
    SetSizerAndFit(outer);
    Centre();
}

void SettingsDialog::reload() {
    Settings &st = Settings::shared();
    frameBase_->SetSelection(st.frameNumberBase());
    // A value that is not one of the choices (the default cache is a quarter of the memory, e.g. 6 GB)
    // is listed as it is, so that it shows and stays until the user picks another.
    cacheChoices_ = st.cacheChoicesMB();
    if (std::find(cacheChoices_.begin(), cacheChoices_.end(), st.cacheMB()) == cacheChoices_.end()) {
        cacheChoices_.push_back(st.cacheMB());
        std::sort(cacheChoices_.begin(), cacheChoices_.end());
    }
    wxArrayString cacheTitles;
    for (int mb : cacheChoices_)
        cacheTitles.Add(mb < 1024        ? wxString::Format("%d MB", mb)
                        : mb % 1024 == 0 ? wxString::Format("%d GB", mb / 1024)
                                         : wxString::Format("%.1f GB", mb / 1024.0));
    cache_->Set(cacheTitles);
    cache_->SetSelection(int(std::find(cacheChoices_.begin(), cacheChoices_.end(), st.cacheMB()) - cacheChoices_.begin()));
    click_->SetSelection(st.singleClickTogglesPlay() ? 0 : 1);
    scroll_->SetSelection(st.scrollStepsFrames() ? 0 : 1);
    hideChoices_ = Settings::controlsHideChoices();
    double hide = st.controlsHideDelay();
    if (std::find(hideChoices_.begin(), hideChoices_.end(), hide) == hideChoices_.end()) {
        hideChoices_.push_back(hide);
        // Shortest first, "never" (0) last.
        std::sort(hideChoices_.begin(), hideChoices_.end(), [](double a, double b) { return (a == 0 ? 1e9 : a) < (b == 0 ? 1e9 : b); });
    }
    wxArrayString hideTitles;
    for (double h : hideChoices_) hideTitles.Add(h == 0 ? wxString("never") : wxString::Format("after %g s", h));
    hide_->Set(hideTitles);
    hide_->SetSelection(int(std::find(hideChoices_.begin(), hideChoices_.end(), hide) - hideChoices_.begin()));
    playOnOpen_->SetSelection(st.playOnOpen() ? 0 : 1);
    subAuto_->SetSelection(st.autoLoadSubtitles() ? 0 : 1);
    const auto &sizes = Settings::subtitleScaleChoices();
    int best = 0;
    for (int i = 0; i < int(sizes.size()); i++)
        if (std::fabs(sizes[size_t(i)] - st.subtitleScale()) < std::fabs(sizes[size_t(best)] - st.subtitleScale())) best = i;
    subSize_->SetSelection(best);
#if defined(__WXMSW__)
    explorer_->SetValue(platform::explorerMenuInstalled());
#endif
}

void SettingsDialog::changed(wxWindow *sender) {
    // Only the setting picked: the others keep what they hold, even values no choice shows exactly
    // (e.g. a subtitle size of 110% set from the Subtitles menu).
    Settings &st = Settings::shared();
    auto picked = [](wxChoice *c, size_t count) { return std::min(size_t(std::max(0, c->GetSelection())), count - 1); };
    if (sender == frameBase_) st.setFrameNumberBase(std::max(0, frameBase_->GetSelection()));
    else if (sender == cache_) {
        int mb = cacheChoices_[picked(cache_, cacheChoices_.size())];
        if (mb != st.cacheMB()) {
            st.setCacheMB(mb);
            CacheBudget::shared().apply();
        }
    } else if (sender == click_) st.setSingleClickTogglesPlay(click_->GetSelection() == 0);
    else if (sender == scroll_) st.setScrollStepsFrames(scroll_->GetSelection() == 0);
    else if (sender == hide_) st.setControlsHideDelay(hideChoices_[picked(hide_, hideChoices_.size())]);
    else if (sender == playOnOpen_) st.setPlayOnOpen(playOnOpen_->GetSelection() == 0);
    else if (sender == subAuto_) st.setAutoLoadSubtitles(subAuto_->GetSelection() == 0);
    else if (sender == subSize_) {
        const auto &sizes = Settings::subtitleScaleChoices();
        st.setSubtitleScale(sizes[picked(subSize_, sizes.size())]);
    }
    st.notifyChanged();
}

// MARK: Help

void showShortcutsDialog(wxWindow *parent) {
    wxDialog d(parent, wxID_ANY, "Keyboard & Mouse", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto *s = new wxBoxSizer(wxVERTICAL);
    auto *text = new wxTextCtrl(&d, wxID_ANY, commands::helpText(), wxDefaultPosition, d.FromDIP(wxSize(620, 560)),
                                wxTE_MULTILINE | wxTE_READONLY | wxTE_DONTWRAP | wxBORDER_NONE);
    text->SetFont(theme::monoFont(12));
    s->Add(text, 1, wxEXPAND | wxALL, d.FromDIP(12));
    s->Add(d.CreateStdDialogButtonSizer(wxOK), 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, d.FromDIP(12));
    d.SetSizerAndFit(s);
    d.Centre();
    d.ShowModal();
}

void showAboutDialog(wxWindow *parent) {
    const wxString libraries = wxString::Format(utf8("wxWidgets %d.%d.%d · FFmpeg %s · libass · miniaudio"), wxMAJOR_VERSION,
                                                wxMINOR_VERSION, wxRELEASE_NUMBER, av_version_info());
    // macOS: the standard About panel (name, icon and version from the bundle).
    if (platform::showStandardAboutPanel("Frame-accurate video player for frame-by-frame analysis.\n" + libraries)) return;
    wxAboutDialogInfo info;
    info.SetName("TPlayer");
    info.SetVersion(appVersion());
    info.SetDescription("Frame-accurate video player for frame-by-frame analysis.\n\n" + libraries);
    wxIconBundle icons = appIcons();
    if (!icons.IsEmpty()) info.SetIcon(icons.GetIcon(wxSize(128, 128), wxIconBundle::FALLBACK_NEAREST_LARGER));
    wxAboutBox(info, parent);
}

} // namespace tp
