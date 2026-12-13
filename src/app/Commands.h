#pragma once
// Every command of the app in one table: the menu bar (IINA layout), single-key handling in the
// player window (with key repeat) and the keyboard shortcut help are all built from it.

#include <wx/string.h>

#include <functional>
#include <vector>

class wxKeyEvent;
class wxMenuBar;
class wxTopLevelWindow;

namespace tp {

class PlayerFrame;

/// mods: wxMOD_CONTROL = ⌘ on macOS / Ctrl elsewhere, wxMOD_RAW_CONTROL = the Control key on macOS
/// (the same as wxMOD_CONTROL elsewhere), wxMOD_ALT, wxMOD_SHIFT.
/// code: WXK_* or a character (letters in upper case).
struct KeySpec {
    int mods = 0;
    int code = 0;
    bool operator==(const KeySpec &o) const { return mods == o.mods && code == o.code; }
};

struct CommandTarget {
    PlayerFrame *player = nullptr;      // the player the command is for, if any
    wxTopLevelWindow *window = nullptr; // the active window, if any
};

struct Command {
    enum Kind { Item, Separator, Submenu };
    /// What a command needs: a player window, nothing (app commands) or any window.
    enum Scope { Player, App, Window };
    /// For player commands: what must be loaded.
    enum Need { None, Video, Audio };

    Kind kind = Item;
    wxString menu, title;
    std::vector<KeySpec> keys;
    std::function<void(const CommandTarget &, bool repeat)> run;
    Scope scope = Player;
    Need need = Video;
    bool checkable = false;
    /// wxID_EXIT, wxID_ABOUT, ... (macOS moves these to the app menu; Edit items reach text fields).
    int stdId = 0;
    /// Items whose title or check mark follows the player ("play", "mute", ...); Submenu: its name.
    wxString tag;
    /// Menu item id.
    int id = 0;
};

namespace commands {

enum : int {
    kBase = 6000,
    kRecentBase = 7000, // Open Recent items
    kRecentClear = 7099,
    kAudioTrackBase = 7100, // Off = kAudioTrackBase, tracks from + 1
    kSubtitleTrackBase = 7300,
    kSpeedBase = 7500, // controller speed menu
};

const std::vector<Command> &table();
const Command *byId(int id);
const Command *byTag(const wxString &tag);
/// Menu title without mnemonics, as the script's "action" names it ("Next Frame").
const Command *byTitle(const wxString &title);

/// Key of a key event, normalised: shifted punctuation becomes Shift + the unshifted key (US layout),
/// letters are upper case.
KeySpec fromEvent(const wxKeyEvent &e);
KeySpec normalize(KeySpec k);
/// Parses script keys: "Shift+Right", "Ctrl+J" (⌘ on macOS), "RawCtrl+-", "Space", ".", "Alt+,".
bool parse(const wxString &s, KeySpec &out);
/// The command for a key: exact match first, then without Shift (Shift+L acts as L).
const Command *match(const KeySpec &k);
/// "⌘J" on macOS, "Ctrl+J" elsewhere.
wxString label(const KeySpec &k);
/// Keyboard & mouse help, from the table.
wxString helpText();

/// Menu bar: for a player window, or (macOS) the one shown while no player window is active, with the
/// player commands disabled.
wxMenuBar *buildMenuBar(bool forPlayer);

/// Whether a command can run for a target (menu item enabled state).
bool canRun(const Command &c, const CommandTarget &t);
/// Runs a command if it can run. True if it ran.
bool run(const Command &c, const CommandTarget &t, bool repeat);

} // namespace commands
} // namespace tp
