#pragma once
// The small windows: welcome (recent files), settings, keyboard shortcuts, about.

#include <wx/bitmap.h>
#include <wx/bmpbndl.h>
#include <wx/dialog.h>
#include <wx/frame.h>
#include <wx/iconbndl.h>

#include <vector>

class wxCheckBox;
class wxChoice;

namespace tp {

class RecentList;

/// The app icon (embedded PNG) at a size in DIP of `w`.
wxBitmapBundle appIcon(int size);
wxIconBundle appIcons();
wxString appVersion();

/// IINA-style welcome window shown when the app starts without a file: the app name and an Open
/// button on the left, recent files on the right.
class WelcomeWindow : public wxFrame {
public:
    WelcomeWindow();
    void reload();

private:
    void openSelected();
    RecentList *recent_ = nullptr;
};

/// Settings… : the options that are not per-window actions.
class SettingsDialog : public wxDialog {
public:
    explicit SettingsDialog(wxWindow *parent);
    void reload();

private:
    void changed(wxWindow *sender);
    wxChoice *frameBase_ = nullptr, *cache_ = nullptr, *click_ = nullptr, *scroll_ = nullptr, *hide_ = nullptr,
                   *subAuto_ = nullptr, *subSize_ = nullptr, *playOnOpen_ = nullptr;
#if defined(__WXMSW__)
    wxCheckBox *explorer_ = nullptr;
#endif
    std::vector<int> cacheChoices_;     // MB, in cache_'s order
    std::vector<double> hideChoices_;   // seconds (0 = never), in hide_'s order
};

void showShortcutsDialog(wxWindow *parent);
void showAboutDialog(wxWindow *parent);

} // namespace tp
