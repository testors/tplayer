#pragma once
// Small platform services the toolkit does not cover (macOS: PlatformMac.mm, Windows:
// PlatformWin.cpp, Linux: PlatformGtk.cpp).

#include <wx/gdicmn.h>
#include <wx/string.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "FrameExport.h"

class wxChoice;
class wxStaticText;
class wxTopLevelWindow;
class wxWindow;

namespace tp::platform {

/// Once, at startup: services (macOS Finder service), menu key handling.
/// `encodeFiles` receives selections from the Finder service.
void initialize(std::function<void(const std::vector<wxString> &)> encodeFiles);

/// Player windows: the picture reaches the top edge, the title bar floats over it (macOS).
void setUpPlayerWindow(wxTopLevelWindow *w);
/// Title bar opacity (0 hidden ... 1 shown) where the title bar floats over the video.
void setTitlebarAlpha(wxTopLevelWindow *w, double alpha);
/// Welcome window: content under a transparent title bar, moved by its background (macOS).
void setUpWelcomeWindow(wxTopLevelWindow *w);
/// Height of a title bar drawn over the content (0 when the title bar is outside the content).
int titlebarOverlayHeight(wxTopLevelWindow *w);
/// Resizing keeps the content at this aspect ratio (0: free).
void setContentAspectRatio(wxTopLevelWindow *w, double width, double height);
/// Starts moving the window with the mouse (call from a left-button drag). False if unsupported.
bool beginWindowDrag(wxTopLevelWindow *w);

/// Shows files in Finder / Explorer / the file manager.
void revealInFileManager(const std::vector<wxString> &paths);
/// Copies an image (macOS: PNG and TIFF, so 16-bit pictures stay exact).
bool copyImageToClipboard(const RGBImage &img);
/// Adds a file to the system's recent documents (macOS Dock menu).
void noteRecentDocument(const wxString &path);
/// Recent documents the system remembers for this app (macOS; empty elsewhere).
std::vector<wxString> systemRecentDocuments();
void clearSystemRecentDocuments();

/// Details of the scroll event being handled (macOS: trackpad phases and precise deltas).
struct ScrollInfo {
    bool valid = false;    // false: use the toolkit's wheel rotation
    bool precise = false;  // pixel deltas (trackpad, Magic Mouse)
    bool momentum = false; // inertia after the fingers left
    bool began = false;    // first event of a gesture
    double dx = 0, dy = 0; // y > 0: content moves down (scroll up)
};
ScrollInfo currentScrollEvent();

/// Seconds within which a second click makes a double click.
double doubleClickInterval();
/// Hides the pointer until it moves (full screen playback).
void hideCursorUntilMouseMoves();

/// Calls `f` (UI thread) with a cache factor: 1 normal, 0.5 warning, 0.25 critical memory pressure.
void startMemoryPressureMonitor(std::function<void(double)> f);

/// Choose files and folders in one panel (macOS). nullopt where the system dialog cannot mix them.
std::optional<std::vector<wxString>> chooseFilesAndFolders(wxWindow *parent, const wxString &message);
/// The menu titled "Window" lists the open windows (macOS; call after the menu bar changed).
void updateWindowsMenu();

/// Brings all app windows to the front (Window ▸ Bring All to Front).
void arrangeInFront();
/// Makes the app frontmost.
void activateApp();

/// Close / Minimize / Zoom for a system window in front (macOS: the About panel, which is not a
/// toolkit window). False when the front window is one of ours.
enum class WindowCommand { Close, Minimize, Zoom };
bool commandForSystemWindow(WindowCommand c);

/// Moves and resizes a window to `frame` (outer rectangle, toolkit coordinates). macOS animates the
/// change; elsewhere it is immediate.
void setWindowFrame(wxTopLevelWindow *w, const wxRect &frame, bool animate);
/// The system's standard About panel with `credits` (macOS). False where there is none.
bool showStandardAboutPanel(const wxString &credits);

/// Per-item tooltips of a choice control (macOS pop-up menus). Elsewhere the control's own tooltip
/// shows the selected item.
void setChoiceItemTooltips(wxChoice *c, const std::vector<wxString> &tips);
/// The label's text can be selected with the mouse and copied (macOS, Linux). False if unsupported.
bool makeLabelSelectable(wxStaticText *label);
/// Copies the text selected in a selectable label of `w`, if any (Edit ▸ Copy goes there first).
bool copySelectedLabelText(wxTopLevelWindow *w);

/// Accessibility (screen readers) for controls drawn inside a window rather than made of native
/// widgets: the video controller, the sidebar's zoom picker. Everything is asked for when needed.
struct AccessibleItem {
    enum Role { Button, Slider, Text, PopUp, Radio };
    Role role = Button;
    std::function<wxString()> label;
    std::function<wxString()> value;            // sliders, text
    std::function<std::optional<wxRect>()> rect; // in the window's client coordinates; nullopt: not shown
    std::function<bool()> enabled;               // default: enabled
    std::function<bool()> selected;              // radio buttons
    std::function<void()> press;
    std::function<void(int)> adjust;             // sliders: +1 / -1
};
/// Replaces the accessible items of `w` (macOS, Windows; nothing on Linux).
void setAccessibleItems(wxWindow *w, std::vector<AccessibleItem> items);

#if defined(_WIN32)
/// Explorer context menu "Encode with TPlayer" for videos and folders (per user, HKCU).
bool explorerMenuInstalled();
void setExplorerMenu(bool on);
#endif

} // namespace tp::platform
