#include "App.h"

#include <wx/filedlg.h>
#include <wx/dirdlg.h>
#include <wx/filename.h>
#include <wx/ipc.h>
#include <wx/log.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/stdpaths.h>
#include <wx/textfile.h>
#include <wx/timer.h>
#include <wx/uilocale.h>
#include <wx/utils.h>

#if defined(__WXMSW__)
#include <wx/msw/wrapwin.h>
#include <timeapi.h>
#elif !defined(__WXOSX__)
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>

#include "Background.h"
#include "Commands.h"
#include "EncodeWindow.h"
#include "Platform.h"
#include "PlayerFrame.h"
#include "Settings.h"
#include "Util.h"
#include "VideoSource.h"
#include "AppWindows.h"
#include "WxText.h"

wxIMPLEMENT_APP(tp::App);

namespace tp {

// MARK: Single instance (Windows, Linux): later launches hand their arguments to the first one.

namespace {
wxString instanceName(bool test) {
    wxString user = wxGetUserId();
    if (user.empty()) user = "default";
    return "TPlayer-" + user + (test ? "-test" : "");
}

#if !defined(__WXMSW__) && !defined(__WXOSX__)
/// A directory only this user can use: $XDG_RUNTIME_DIR, or TPlayer-<uid> made with mode 0700 in the
/// temporary folder. Not the shared /tmp itself, where another user could create the socket first and
/// receive the paths opened here.
wxString privateRuntimeDir() {
    auto isPrivate = [](const std::string &d) {
        struct stat st;
        return lstat(d.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == getuid() && (st.st_mode & 077) == 0;
    };
    wxString runtime;
    if (wxGetEnv("XDG_RUNTIME_DIR", &runtime) && !runtime.empty() && isPrivate(U(runtime))) return runtime;
    std::string dir = U(wxFileName::GetTempDir()) + "/TPlayer-" + std::to_string(getuid());
    mkdir(dir.c_str(), 0700);
    return isPrivate(dir) ? W(dir) : wxString();
}
#endif

#if !defined(__WXOSX__)
/// Empty when there is no safe place for it (no single instance then).
wxString ipcService(bool test) {
#if defined(__WXMSW__)
    return instanceName(test); // DDE service name
#else
    wxString dir = privateRuntimeDir();
    return dir.empty() ? wxString() : wxFileName(dir, instanceName(test) + ".sock").GetFullPath();
#endif
}
#endif

std::vector<wxString> splitLines(const wxString &s) {
    std::vector<wxString> out;
    for (const wxString &l : wxSplit(s, '\n', 0))
        if (!l.empty()) out.push_back(l);
    return out;
}

wxString videoWildcard() {
    wxString pats;
    for (const std::string &e : videoFileExtensions()) {
        wxString x = W(e);
        if (!pats.empty()) pats += ";";
        pats += "*." + x;
#if defined(__WXGTK__)
        pats += ";*." + x.Upper(); // GTK patterns are case sensitive
#endif
    }
    return "Videos|" + pats + "|All files|*";
}
} // namespace

class InstanceConnection : public wxConnection {
public:
    // Text, decoded by wx from whatever the transport carries (UTF-8 over the socket, UTF-16 over DDE).
    bool OnExec(const wxString &, const wxString &text) override {
        wxString s = text;
        while (!s.empty() && s.Last() == '\0') s.RemoveLast();
        std::vector<wxString> args = splitLines(s);
        postToUI([args] { App::get().handleArguments(args, true); });
        return true;
    }
};

class InstanceServer : public wxServer {
public:
    wxConnectionBase *OnAcceptConnection(const wxString &topic) override {
        return topic == "args" ? new InstanceConnection() : nullptr;
    }
};

#if !defined(__WXOSX__)
static bool forwardToRunningInstance(const std::vector<wxString> &args, const wxString &service) {
    if (service.empty()) return false;
    wxString joined;
    for (const wxString &a : args) {
        wxString v = a;
        if (!a.StartsWith("-") && (wxFileExists(a) || wxDirExists(a))) {
            wxFileName fn(a);
            fn.MakeAbsolute();
            v = fn.GetFullPath();
        }
        joined << v << "\n";
    }
    wxLogNull quiet;
    wxClient client;
    // The first instance may still be starting (Explorer starts one TPlayer per selected item at the
    // same moment): keep trying while its server comes up.
    for (int attempt = 0; attempt < 30; attempt++) {
        if (attempt > 0) wxMilliSleep(100);
        std::unique_ptr<wxConnectionBase> c(client.MakeConnection("localhost", service, "args"));
        if (!c) continue;
#if defined(__WXMSW__)
        AllowSetForegroundWindow(ASFW_ANY); // the running instance may bring its window forward
#endif
        bool ok = c->Execute(joined); // as text: DDE (Windows) refuses other formats
        c->Disconnect();
        return ok;
    }
    return false;
}
#endif

// MARK: App

App &App::get() { return wxGetApp(); }

bool App::OnInit() {
    std::vector<wxString> args;
    for (int i = 1; i < argc; i++) args.push_back(argv[i]);
    testMode = std::find(args.begin(), args.end(), "--test") != args.end();
    for (size_t i = 0; i + 1 < args.size(); i++)
        if (args[i] == "--script") {
            wxTextFile f(args[i + 1]);
            if (f.Open(wxConvUTF8))
                for (wxString l = f.GetFirstLine(); !f.Eof(); l = f.GetNextLine()) script.push_back(l);
            if (f.IsOpened() && f.GetLineCount() > 0 && script.size() < f.GetLineCount()) script.push_back(f.GetLastLine());
        }
    Settings::useTestStore(testMode);
    if (testMode) delete wxLog::SetActiveTarget(new wxLogStderr()); // no message boxes in unattended runs
    SetAppName("TPlayer");
    SetAppDisplayName("TPlayer");
    SetVendorName("TPlayer");
    wxImage::AddHandler(new wxPNGHandler());
#if wxCHECK_VERSION(3, 3, 0)
    SetAppearance(Appearance::Dark); // also the dark mode of Windows 10/11
#endif
    {
        // Subtitle tracks in the user's language are preferred.
        wxString lang = wxUILocale::GetLanguageCanonicalName(wxUILocale::GetSystemLanguage());
        if (!lang.empty()) setUserLanguage(U(lang.BeforeFirst('_').BeforeFirst('-').Lower()));
    }
#if defined(__WXMSW__)
    timeBeginPeriod(1); // precise sleeps for the playback clock
#endif

#if !defined(__WXOSX__) // macOS: Launch Services keeps one instance and sends files to it
    instance_ = std::make_unique<wxSingleInstanceChecker>(instanceName(testMode));
    const wxString service = ipcService(testMode);
    if (instance_->IsAnotherRunning()) {
        if (forwardToRunningInstance(args, service)) return false;
        // It does not answer: run on our own, leaving its server alone.
    } else if (!service.empty()) {
        wxLogNull quiet;
#if !defined(__WXMSW__)
        wxRemoveFile(service); // stale socket after a crash
#endif
        server_ = std::make_unique<InstanceServer>();
        if (!server_->Create(service)) server_.reset();
    }
#endif

    platform::initialize([this](const std::vector<wxString> &files) { showEncoder(files); });
    platform::startMemoryPressureMonitor([](double f) { CacheBudget::shared().setPressureFactor(f); });
#if defined(__WXOSX__)
    // The menu bar while no player window is active (welcome, settings, encoding windows).
    commonMenuBar_ = commands::buildMenuBar(false);
    wxMenuBar::MacSetCommonMenuBar(commonMenuBar_);
    SetExitOnFrameDelete(false); // a Mac app stays open without windows
#endif
    bindMenuEvents();
    postToUI([] { platform::updateWindowsMenu(); });
    handleArguments(args, false);
#if defined(__WXOSX__)
    // Started from a terminal: come to the front (not in unattended tests).
    if (!testMode) platform::activateApp();
#endif
    return true;
}

int App::OnRun() { return wxApp::OnRun(); }

int App::OnExit() {
    quitting_ = true;
    server_.reset();
    instance_.reset();
    Settings::shared().flush();
    waitForBackgroundTasks(2);
#if defined(__WXMSW__)
    timeEndPeriod(1);
#endif
    return wxApp::OnExit();
}

void App::bindMenuEvents() {
    // Menus of windows without their own menu bar (the macOS common menu bar) end up here.
    Bind(wxEVT_MENU, [this](wxCommandEvent &e) {
        using namespace commands;
        int id = e.GetId();
        if (id >= kRecentBase && id < kRecentClear) return openRecent(id - kRecentBase);
        if (id == kRecentClear) return clearRecent();
        if (const Command *c = byId(id)) {
            CommandTarget t{activePlayer(), activeWindow()};
            if (!run(*c, t, false)) wxBell();
            return;
        }
        e.Skip();
    });
    Bind(wxEVT_MENU_OPEN, [this](wxMenuEvent &e) {
        e.Skip();
        if (!commonMenuBar_ || !e.GetMenu()) return;
        const Command *c = commands::byTag("recent");
        wxMenuItem *it = c ? commonMenuBar_->FindItem(c->id) : nullptr;
        if (it && it->GetSubMenu() == e.GetMenu()) fillRecentMenu(e.GetMenu());
    });
    Bind(wxEVT_ACTIVATE_APP, [](wxActivateEvent &e) {
        e.Skip();
        postToUI([] { platform::updateWindowsMenu(); });
    });
}

#if defined(__WXOSX__)
void App::MacOpenFiles(const wxArrayString &files) {
    for (const wxString &f : files) openFile(f);
}

void App::MacReopenApp() {
    // Dock icon clicked: show something.
    for (wxWindowList::iterator it = wxTopLevelWindows.begin(); it != wxTopLevelWindows.end(); ++it) {
        wxTopLevelWindow *w = dynamic_cast<wxTopLevelWindow *>(*it);
        if (w && w->IsShown()) {
            if (w->IsIconized()) w->Iconize(false);
            w->Raise();
            return;
        }
    }
    showWelcome();
}
#endif

void App::handleArguments(const std::vector<wxString> &args, bool fromOtherInstance) {
    bool opened = false;
    for (size_t i = 0; i < args.size(); i++) {
        const wxString &a = args[i];
        if (a == "--encode") {
            // Explorer starts one TPlayer per selected item: gather them into one window.
            std::vector<wxString> files(args.begin() + long(i) + 1, args.end());
            startEncodeGathering(files);
            return;
        }
        if (a == "--script") {
            i++;
            continue;
        }
        if (a.StartsWith("-")) continue;
        if (wxFileExists(a)) {
            openFile(a);
            opened = true;
        }
    }
    if (opened) return;
    if (fromOtherInstance) {
        // Launched again without files: bring this instance forward.
        if (wxTopLevelWindow *w = activeWindow()) w->Raise();
        else showWelcome();
        platform::activateApp();
        return;
    }
    // Files from the Finder arrive just after launch: show the welcome window only if none came.
    auto *t = new wxTimer();
    t->Bind(wxEVT_TIMER, [this, t](wxTimerEvent &) {
        t->Stop();
        postToUI([t] { delete t; });
        if (players_.empty() && encoders_.empty() && !openedSomething_ && !quitting_) showWelcome();
    });
    t->StartOnce(400);
}

void App::startEncodeGathering(const std::vector<wxString> &files) {
    for (const wxString &f : files)
        if (std::find(pendingEncode_.begin(), pendingEncode_.end(), f) == pendingEncode_.end()) pendingEncode_.push_back(f);
    openedSomething_ = true;
    if (encodeTimerRunning_) return;
    encodeTimerRunning_ = true;
    auto *t = new wxTimer();
    t->Bind(wxEVT_TIMER, [this, t](wxTimerEvent &) {
        t->Stop();
        postToUI([t] { delete t; });
        encodeTimerRunning_ = false;
        std::vector<wxString> sel;
        sel.swap(pendingEncode_);
        if (!sel.empty()) showEncoder(sel);
    });
    t->StartOnce(600);
}

void App::openFile(const wxString &path) {
    openedSomething_ = true;
    if (!wxFileExists(path)) {
        wxMessageBox("File not found: " + path, "TPlayer", wxOK | wxICON_WARNING);
        return;
    }
    // A subtitle file goes to the frontmost player.
    if (SubtitleSource::isSubtitleFile(U(path))) {
        if (PlayerFrame *p = activePlayer() ? activePlayer() : (players_.empty() ? nullptr : players_.back())) {
            p->loadSubtitleFile(path);
            return;
        }
    }
    std::string canon = canonicalPath(U(path));
    // The same file twice: bring its window to the front (like a document app).
    for (PlayerFrame *p : players_)
        if (canonicalPath(U(p->path())) == canon) {
            if (p->IsIconized()) p->Iconize(false);
            p->Raise();
            return;
        }
    auto *w = new PlayerFrame(W(canon));
    players_.push_back(w);
    if (!script.empty()) {
        w->runScript(script);
        script.clear();
    }
    w->Show();
    if (!testMode) w->Raise(); // tests run in the background
    closeWelcome();
}

void App::openDialog(wxWindow *parent) {
    wxFileDialog d(parent, "Open Video", "", "", videoWildcard(), wxFD_OPEN | wxFD_MULTIPLE | wxFD_FILE_MUST_EXIST);
    if (d.ShowModal() != wxID_OK) return;
    wxArrayString files;
    d.GetPaths(files);
    for (const wxString &f : files) openFile(f);
}

void App::fillRecentMenu(wxMenu *menu) {
    while (menu->GetMenuItemCount() > 0) menu->Destroy(menu->FindItemByPosition(0));
    std::vector<wxString> recent = Settings::shared().recentFiles();
    for (size_t i = 0; i < recent.size() && i < 50; i++)
        menu->Append(commands::kRecentBase + int(i), fileNameOf(recent[i]), recent[i]);
    if (recent.empty()) menu->Append(wxID_ANY, "No Recent Files")->Enable(false);
    menu->AppendSeparator();
    menu->Append(commands::kRecentClear, "Clear Menu")->Enable(!recent.empty());
}

void App::openRecent(int i) {
    std::vector<wxString> recent = Settings::shared().recentFiles();
    if (i >= 0 && i < int(recent.size())) openFile(recent[size_t(i)]);
}

void App::clearRecent() {
    Settings::shared().clearRecentFiles();
    platform::clearSystemRecentDocuments();
    if (welcome_) welcome_->reload();
}

void App::showWelcome() {
    if (!welcome_) welcome_ = new WelcomeWindow();
    welcome_->reload();
    welcome_->Show();
    welcome_->Raise();
    postToUI([] { platform::updateWindowsMenu(); });
}

void App::closeWelcome() {
    if (!welcome_) return;
    WelcomeWindow *w = welcome_;
    welcome_ = nullptr;
    w->Destroy();
}

void App::welcomeClosed() { welcome_ = nullptr; }

void App::showEncoder(const std::vector<wxString> &selection) {
    if (selection.empty()) return;
    openedSomething_ = true;
    auto *w = new EncodeWindow(selection);
    encoders_.push_back(w);
    w->Show();
    w->Raise();
    platform::activateApp();
    closeWelcome();
}

void App::startEncodingForTest(const wxString &output) {
    if (!encoders_.empty()) encoders_.back()->startInto(output);
}

void App::encoderClosed(EncodeWindow *w) { encoders_.erase(std::remove(encoders_.begin(), encoders_.end(), w), encoders_.end()); }

void App::encodeVideosDialog(wxWindow *parent) {
    std::vector<wxString> files;
    if (auto chosen = platform::chooseFilesAndFolders(parent, "Choose videos or folders to encode.")) {
        files = *chosen;
    } else {
        // The system dialog picks either files or a folder.
        wxMessageDialog ask(parent, "Choose video files, or a folder (its videos are encoded).", "Encode Videos",
                            wxYES_NO | wxCANCEL | wxICON_QUESTION);
        ask.SetYesNoCancelLabels(utf8("Choose Files…"), utf8("Choose a Folder…"), "Cancel");
        int r = ask.ShowModal();
        if (r == wxID_YES) {
            wxFileDialog d(parent, "Choose videos to encode", "", "", videoWildcard(), wxFD_OPEN | wxFD_MULTIPLE | wxFD_FILE_MUST_EXIST);
            if (d.ShowModal() == wxID_OK) {
                wxArrayString a;
                d.GetPaths(a);
                files.assign(a.begin(), a.end());
            }
        } else if (r == wxID_NO) {
            wxDirDialog d(parent, "Choose a folder of videos to encode", "", wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
            if (d.ShowModal() == wxID_OK) files.push_back(d.GetPath());
        }
    }
    if (!files.empty()) showEncoder(files);
}

void App::showSettings() {
    if (!settings_) {
        settings_ = new SettingsDialog(nullptr);
        settings_->Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent &) {
            if (settings_) settings_->Destroy();
            settings_ = nullptr;
        });
    }
    settings_->reload();
    settings_->Show();
    settings_->Raise();
}

void App::settingsClosed() { settings_ = nullptr; }

void App::showShortcuts(wxWindow *parent) { showShortcutsDialog(parent); }

void App::showAbout(wxWindow *parent) { showAboutDialog(parent); }

void App::bringAllToFront() { platform::arrangeInFront(); }

/// The window that has the keyboard (macOS: the key window, also a dialog such as Settings), if any.
static wxTopLevelWindow *keyWindow() {
    for (wxWindowList::const_iterator it = wxTopLevelWindows.begin(); it != wxTopLevelWindows.end(); ++it) {
        auto *t = dynamic_cast<wxTopLevelWindow *>(*it);
        if (t && t->IsShown() && !t->IsBeingDeleted() && t->IsActive()) return t;
    }
    wxWindow *a = wxGetActiveWindow();
    return dynamic_cast<wxTopLevelWindow *>(a ? wxGetTopLevelParent(a) : nullptr);
}

PlayerFrame *App::activePlayer() const {
    wxWindow *top = keyWindow();
    for (PlayerFrame *p : players_)
        if (p == top) return p;
    return nullptr;
}

wxTopLevelWindow *App::activeWindow() const {
    if (wxTopLevelWindow *t = keyWindow()) return t;
    for (wxWindowList::const_iterator it = wxTopLevelWindows.begin(); it != wxTopLevelWindows.end(); ++it) {
        auto *t = dynamic_cast<wxTopLevelWindow *>(*it);
        if (t && t->IsShown() && !t->IsBeingDeleted()) return t;
    }
    return nullptr;
}

void App::playerClosed(PlayerFrame *p) { players_.erase(std::remove(players_.begin(), players_.end(), p), players_.end()); }

bool App::confirmQuit() {
    std::vector<EncodeWindow *> running;
    for (EncodeWindow *e : encoders_)
        if (e->isRunning()) running.push_back(e);
    if (running.empty()) return true;
    wxMessageDialog d(activeWindow(), "Quit and discard the file being encoded? Files already finished are kept.",
                      "Encoding is in progress", wxYES_NO | wxICON_WARNING);
    d.SetYesNoLabels("Quit", "Cancel");
    if (d.ShowModal() != wxID_YES) return false;
    for (EncodeWindow *e : running) e->stopAndWait();
    return true;
}

void App::quitAll() {
    if (quitting_) return;
    if (!confirmQuit()) return;
    quitting_ = true;
    std::vector<wxTopLevelWindow *> windows;
    for (wxWindowList::iterator it = wxTopLevelWindows.begin(); it != wxTopLevelWindows.end(); ++it)
        if (auto *t = dynamic_cast<wxTopLevelWindow *>(*it)) windows.push_back(t);
    for (wxTopLevelWindow *t : windows) t->Close(true);
    ExitMainLoop();
}

#if defined(__WXOSX__)
bool App::OSXOnShouldTerminate() {
    // Quit from the Dock, logout, ...
    if (!quitting_ && !confirmQuit()) return false;
    quitting_ = true;
    return wxApp::OSXOnShouldTerminate();
}
#endif

} // namespace tp
