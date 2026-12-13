#pragma once
// The application: player windows (one per file), the welcome window, settings, batch encoding,
// single instance handling and the command line.

#include <wx/app.h>
#include <wx/snglinst.h>

#include <memory>
#include <vector>

class wxMenu;
class wxMenuBar;
class wxTopLevelWindow;
class wxWindow;

namespace tp {

class EncodeWindow;
class PlayerFrame;
class SettingsDialog;
class WelcomeWindow;
class InstanceServer;

class App : public wxApp {
public:
    static App &get();

    bool OnInit() override;
    int OnExit() override;
    int OnRun() override;
#if defined(__WXOSX__)
    void MacOpenFiles(const wxArrayString &files) override;
    void MacReopenApp() override;
    void MacNewFile() override {}
    bool OSXOnShouldTerminate() override;
#endif

    /// Opens a video in a player window (brings an open one forward); subtitle files go to the
    /// frontmost player.
    void openFile(const wxString &path);
    void openDialog(wxWindow *parent);
    /// Open Recent: fills the menu (ids commands::kRecentBase + i, Clear Menu).
    void fillRecentMenu(wxMenu *menu);
    void openRecent(int i);
    void clearRecent();

    void showWelcome();
    void closeWelcome();
    /// Batch encoding window for files / folders.
    void showEncoder(const std::vector<wxString> &selection);
    void encodeVideosDialog(wxWindow *parent);
    void showSettings();
    void showShortcuts(wxWindow *parent);
    void showAbout(wxWindow *parent);
    void bringAllToFront();
    /// Quit (asks first while videos are being encoded).
    void quitAll();

    /// The player window the menus act on: the active one, else the frontmost.
    PlayerFrame *activePlayer() const;
    wxTopLevelWindow *activeWindow() const;
    const std::vector<PlayerFrame *> &players() const { return players_; }
    void playerClosed(PlayerFrame *p);
    void encoderClosed(EncodeWindow *w);
    void welcomeClosed();
    void settingsClosed();

    /// Arguments of this or another instance (files, --encode).
    /// Tests: the last encode window encodes into `output` without asking.
    void startEncodingForTest(const wxString &output);
    void handleArguments(const std::vector<wxString> &args, bool fromOtherInstance);

    /// --test: separate settings and silent sound; --script FILE: commands for the first window.
    bool testMode = false;
    std::vector<wxString> script;

private:
    bool confirmQuit();
    void bindMenuEvents();
    void startEncodeGathering(const std::vector<wxString> &files);

    std::vector<PlayerFrame *> players_;
    std::vector<EncodeWindow *> encoders_;
    WelcomeWindow *welcome_ = nullptr;
    SettingsDialog *settings_ = nullptr;
    std::unique_ptr<wxSingleInstanceChecker> instance_;
    std::unique_ptr<InstanceServer> server_;
    std::vector<wxString> pendingEncode_;
    bool encodeTimerRunning_ = false;
    bool openedSomething_ = false;
    bool quitting_ = false;
    wxMenuBar *commonMenuBar_ = nullptr;
};

} // namespace tp
