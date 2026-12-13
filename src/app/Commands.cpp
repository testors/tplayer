#include "Commands.h"

#include <wx/accel.h>
#include <wx/event.h>
#include <wx/menu.h>
#include <wx/textctrl.h>
#include <wx/toplevel.h>

#include <map>

#include "App.h"
#include "Platform.h"
#include "PlayerFrame.h"
#include "WxText.h"

namespace tp::commands {

namespace {

constexpr int CMD = wxMOD_CONTROL; // ⌘ on macOS, Ctrl elsewhere
constexpr int RAWCTRL = wxMOD_RAW_CONTROL;
constexpr int ALT = wxMOD_ALT;
constexpr int SHIFT = wxMOD_SHIFT;

KeySpec K(int code, int mods = 0) { return {mods, code}; }

/// Shifted characters of the US layout and their keys.
int unshifted(int c) {
    static const std::map<int, int> m = {
        {'{', '['}, {'}', ']'}, {'<', ','}, {'>', '.'}, {'+', '='}, {'_', '-'}, {'?', '/'}, {':', ';'}, {'"', '\''},
        {'|', '\\'}, {'~', '`'}, {'!', '1'}, {'@', '2'}, {'#', '3'}, {'$', '4'}, {'%', '5'}, {'^', '6'}, {'&', '7'},
        {'*', '8'}, {'(', '9'}, {')', '0'},
    };
    auto it = m.find(c);
    return it == m.end() ? 0 : it->second;
}

/// The player a command applies to.
PlayerFrame *P(const CommandTarget &t) { return t.player; }

/// Cut / Copy / Paste / Select All: text fields first (the sidebar's frame field, dialogs), then the
/// player (its "go to frame" field, or the frame itself for Copy).
void editCommand(const CommandTarget &t, int id) {
    // Text selected in a sidebar value is copied before the frame.
    if (id == wxID_COPY && t.window && platform::copySelectedLabelText(t.window)) return;
    if (auto *tc = dynamic_cast<wxTextCtrl *>(wxWindow::FindFocus())) {
        switch (id) {
        case wxID_CUT: tc->Cut(); break;
        case wxID_COPY: tc->Copy(); break;
        case wxID_PASTE: tc->Paste(); break;
        case wxID_SELECTALL: tc->SelectAll(); break;
        default: break;
        }
        return;
    }
    if (t.player) t.player->editCommand(id);
    else wxBell();
}

std::vector<Command> makeTable() {
    using C = Command;
    std::vector<Command> v;
    auto item = [&](const char *menu, const wxString &title, std::vector<KeySpec> keys,
                    std::function<void(const CommandTarget &, bool)> run, C::Scope scope = C::Player,
                    C::Need need = C::Video) -> Command & {
        Command c;
        c.menu = menu;
        c.title = title;
        c.keys = std::move(keys);
        c.run = std::move(run);
        c.scope = scope;
        c.need = need;
        v.push_back(std::move(c));
        return v.back();
    };
    auto sep = [&](const char *menu) {
        Command c;
        c.kind = C::Separator;
        c.menu = menu;
        v.push_back(c);
    };
    auto sub = [&](const char *menu, const char *title, const char *tag) {
        Command c;
        c.kind = C::Submenu;
        c.menu = menu;
        c.title = title;
        c.tag = tag;
        v.push_back(c);
    };
    auto app = [](auto f) { return [f](const CommandTarget &, bool) { f(); }; };
    auto pl = [](auto f) {
        return [f](const CommandTarget &t, bool r) {
            if (PlayerFrame *p = P(t)) f(p, r);
        };
    };

#if defined(__WXOSX__)
    const std::vector<KeySpec> fullScreenKeys{K('F', CMD | RAWCTRL)}, zoomInKeys{K('+', CMD), K('=', CMD), K('+'), K('=')},
        zoomOutKeys{K('-', CMD), K('-'), K('_')}, audioEarlierKeys{K('-', RAWCTRL)}, audioLaterKeys{K('=', RAWCTRL)},
        helpKeys{K('/', CMD)};
#else
    const std::vector<KeySpec> fullScreenKeys{K(WXK_F11)}, zoomInKeys{K('+'), K('=')}, zoomOutKeys{K('-'), K('_')},
        audioEarlierKeys{K('-', CMD)}, audioLaterKeys{K('=', CMD)}, helpKeys{K(WXK_F1)};
#endif

    // File
    item("&File", "&Open...", {K('O', CMD)}, [](const CommandTarget &t, bool) { App::get().openDialog(t.window); }, C::App);
    sub("&File", "Open &Recent", "recent");
    sep("&File");
    item("&File", "&Encode This Video...", {K('E', CMD | SHIFT)},
         pl([](PlayerFrame *p, bool) { App::get().showEncoder({p->path()}); }), C::Player, C::None);
    item("&File", "Encode &Videos...", {K('E', CMD | ALT)},
         [](const CommandTarget &t, bool) { App::get().encodeVideosDialog(t.window); }, C::App);
    sep("&File");
    item("&File", "&Close", {K('W', CMD)},
         [](const CommandTarget &t, bool) {
             if (platform::commandForSystemWindow(platform::WindowCommand::Close)) return;
             if (t.window) t.window->Close();
         },
         C::Window);
    item("&File", "Se&ttings...", {K(',', CMD)}, app([] { App::get().showSettings(); }), C::App).stdId = wxID_PREFERENCES;
    item("&File", "&Quit TPlayer", {K('Q', CMD)}, app([] { App::get().quitAll(); }), C::App).stdId = wxID_EXIT;

    // Edit (text fields get these first)
    item("&Edit", "Cu&t", {K('X', CMD)}, [](const CommandTarget &t, bool) { editCommand(t, wxID_CUT); }, C::Window).stdId = wxID_CUT;
    v.back().tag = "cut";
    item("&Edit", "&Copy Frame", {K('C', CMD)}, [](const CommandTarget &t, bool) { editCommand(t, wxID_COPY); }, C::Window)
        .stdId = wxID_COPY;
    item("&Edit", "Copy Frame &Info", {K('C', CMD | SHIFT)}, pl([](PlayerFrame *p, bool) { p->copyFrameInfo(); })).tag =
        "copyFrameInfo";
    item("&Edit", "&Paste", {K('V', CMD)}, [](const CommandTarget &t, bool) { editCommand(t, wxID_PASTE); }, C::Window)
        .stdId = wxID_PASTE;
    v.back().tag = "paste";
    item("&Edit", "Select &All", {K('A', CMD)}, [](const CommandTarget &t, bool) { editCommand(t, wxID_SELECTALL); }, C::Window)
        .stdId = wxID_SELECTALL;
    v.back().tag = "selectAll";

    // Playback (actions that repeat with a held key never run ahead of the screen: `repeat`)
    item("&Playback", "Play", {K(WXK_SPACE)}, pl([](PlayerFrame *p, bool r) {
             if (!r) p->playPause();
         })).tag = "play";
    item("&Playback", "Play Forward / Faster", {K('L')}, pl([](PlayerFrame *p, bool r) {
             if (!r) p->playForward();
         }));
    item("&Playback", "Play Backward / Faster", {K('J')}, pl([](PlayerFrame *p, bool r) {
             if (!r) p->playBackward();
         }));
    item("&Playback", "Pause", {K('K')}, pl([](PlayerFrame *p, bool) { p->pausePlayback(); }));
    sep("&Playback");
    item("&Playback", "Jump Forward 5 s", {K(WXK_RIGHT)}, pl([](PlayerFrame *p, bool r) { p->seekSeconds(5, r); }));
    item("&Playback", "Jump Back 5 s", {K(WXK_LEFT)}, pl([](PlayerFrame *p, bool r) { p->seekSeconds(-5, r); }));
    item("&Playback", "Jump Forward 1 s", {K(WXK_UP)}, pl([](PlayerFrame *p, bool r) { p->seekSeconds(1, r); }));
    item("&Playback", "Jump Back 1 s", {K(WXK_DOWN)}, pl([](PlayerFrame *p, bool r) { p->seekSeconds(-1, r); }));
    item("&Playback", "Jump to Beginning", {K(WXK_HOME)}, pl([](PlayerFrame *p, bool) { p->firstFrame(); }));
    item("&Playback", "Jump to End", {K(WXK_END)}, pl([](PlayerFrame *p, bool) { p->lastFrame(); }));
    item("&Playback", "Jump to...", {K('J', CMD)}, pl([](PlayerFrame *p, bool) { p->goToFrame(); }));
    sep("&Playback");
    item("&Playback", "Next Frame", {K('.'), K('>')}, pl([](PlayerFrame *p, bool r) { p->step(1, r); }));
    item("&Playback", "Previous Frame", {K(','), K('<')}, pl([](PlayerFrame *p, bool r) { p->step(-1, r); }));
    item("&Playback", "Next Changed Frame", {K(WXK_RIGHT, SHIFT)}, pl([](PlayerFrame *p, bool r) { p->stepToChange(1, r); }));
    item("&Playback", "Previous Changed Frame", {K(WXK_LEFT, SHIFT)},
         pl([](PlayerFrame *p, bool r) { p->stepToChange(-1, r); }));
    item("&Playback", "Forward 10 Frames", {K('.', ALT)}, pl([](PlayerFrame *p, bool r) { p->step(10, r); }));
    item("&Playback", "Back 10 Frames", {K(',', ALT)}, pl([](PlayerFrame *p, bool r) { p->step(-10, r); }));
    item("&Playback", "Next Keyframe", {K(WXK_RIGHT, ALT)}, pl([](PlayerFrame *p, bool r) { p->goKeyframe(1, r); }));
    item("&Playback", "Previous Keyframe", {K(WXK_LEFT, ALT)}, pl([](PlayerFrame *p, bool r) { p->goKeyframe(-1, r); }));
    sep("&Playback");
    item("&Playback", "Speed Up", {K(']')}, pl([](PlayerFrame *p, bool) { p->speedUp(); }));
    item("&Playback", "Speed Down", {K('[')}, pl([](PlayerFrame *p, bool) { p->speedDown(); }));
    item("&Playback", "Double Speed", {K('}')}, pl([](PlayerFrame *p, bool) { p->doubleSpeed(); }));
    item("&Playback", "Half Speed", {K('{')}, pl([](PlayerFrame *p, bool) { p->halfSpeed(); }));
    item("&Playback", "Normal Speed", {K(WXK_BACK), K(WXK_DELETE)}, pl([](PlayerFrame *p, bool) { p->normalSpeed(); }));

    // Video
    item("&Video", "Enter Full Screen", fullScreenKeys, pl([](PlayerFrame *p, bool) { p->toggleFullScreen(); }), C::Player,
         C::None)
        .tag = "fullscreen";
    item("&Video", "Float on Top", {}, pl([](PlayerFrame *p, bool) { p->toggleFloatOnTop(); }), C::Player, C::None);
    v.back().checkable = true;
    v.back().tag = "float";
    sep("&Video");
    item("&Video", "Half Size", {K('0', CMD)}, pl([](PlayerFrame *p, bool) { p->resizeWindow(0.5); }));
    item("&Video", "Normal Size (100%)", {K('1', CMD)}, pl([](PlayerFrame *p, bool) { p->resizeWindow(1.0); }));
    item("&Video", "Double Size (200%)", {K('2', CMD)}, pl([](PlayerFrame *p, bool) { p->resizeWindow(2.0); }));
    item("&Video", "Fit to Screen", {K('3', CMD)}, pl([](PlayerFrame *p, bool) { p->resizeWindow(std::nullopt); }));
    sep("&Video");
    item("&Video", "Fit Video to Window", {K('F'), K('0')}, pl([](PlayerFrame *p, bool) { p->applyZoom(0); }));
    item("&Video", "Zoom to 100%", {K('1')}, pl([](PlayerFrame *p, bool) { p->applyZoom(1); }));
    item("&Video", "Zoom to 200%", {K('2')}, pl([](PlayerFrame *p, bool) { p->applyZoom(2); }));
    item("&Video", "Zoom to 400%", {K('3')}, pl([](PlayerFrame *p, bool) { p->applyZoom(4); }));
    item("&Video", "Zoom to 800%", {K('4')}, pl([](PlayerFrame *p, bool) { p->applyZoom(8); }));
    item("&Video", "Zoom In", zoomInKeys, pl([](PlayerFrame *p, bool) { p->zoomIn(); }));
    item("&Video", "Zoom Out", zoomOutKeys, pl([](PlayerFrame *p, bool) { p->zoomOut(); }));
    sep("&Video");
    item("&Video", "Save Frame as PNG...", {K('S', CMD | SHIFT)}, pl([](PlayerFrame *p, bool) { p->exportFrame(); })).tag =
        "saveFrame";
    sep("&Video");
    item("&Video", "Frame Info Sidebar", {K('I', CMD)}, pl([](PlayerFrame *p, bool) { p->toggleSidebar(); }), C::Player,
         C::None);
    v.back().checkable = true;
    v.back().tag = "sidebar";
    item("&Video", "Keep Frame OSD on Screen", {K('I')}, pl([](PlayerFrame *p, bool) { p->togglePinOSD(); }), C::Player,
         C::None);
    v.back().checkable = true;
    v.back().tag = "pin";

    // Audio
    item("&Audio", "Mute", {K('M')}, pl([](PlayerFrame *p, bool r) {
             if (!r) p->toggleMute();
         }),
         C::Player, C::Audio);
    v.back().checkable = true;
    v.back().tag = "mute";
    item("&Audio", "Volume Up", {K(WXK_UP, CMD)}, pl([](PlayerFrame *p, bool) { p->volumeUp(); }), C::Player, C::Audio);
    item("&Audio", "Volume Down", {K(WXK_DOWN, CMD)}, pl([](PlayerFrame *p, bool) { p->volumeDown(); }), C::Player, C::Audio);
    sep("&Audio");
    item("&Audio", utf8("Audio Earlier (−0.1 s)"), audioEarlierKeys, pl([](PlayerFrame *p, bool) { p->audioDelayDown(); }),
         C::Player, C::Audio);
    item("&Audio", "Audio Later (+0.1 s)", audioLaterKeys, pl([](PlayerFrame *p, bool) { p->audioDelayUp(); }), C::Player,
         C::Audio);
    item("&Audio", "Reset Audio Delay", {}, pl([](PlayerFrame *p, bool) { p->audioDelayReset(); }), C::Player, C::Audio)
        .tag = "audioDelayReset";
    sep("&Audio");
    sub("&Audio", "Audio Track", "audioTracks");

    // Subtitles
    item("&Subtitles", "Show Subtitles", {K('V')}, pl([](PlayerFrame *p, bool r) {
             if (!r) p->toggleSubtitles();
         }),
         C::Player, C::None);
    v.back().checkable = true;
    v.back().tag = "subtitles";
    sub("&Subtitles", "Subtitle Track", "subtitleTracks");
    item("&Subtitles", "Next Subtitle Track", {K('C')}, pl([](PlayerFrame *p, bool r) {
             if (!r) p->nextSubtitleTrack();
         })).tag = "nextSubtitleTrack";
    item("&Subtitles", "Load Subtitle File...", {K('O', CMD | SHIFT)}, pl([](PlayerFrame *p, bool) { p->loadSubtitles(); }));
    sep("&Subtitles");
    item("&Subtitles", "Previous Subtitle Line", {}, pl([](PlayerFrame *p, bool) { p->previousSubtitleLine(); })).tag =
        "subtitleLinePrev";
    item("&Subtitles", "Next Subtitle Line", {}, pl([](PlayerFrame *p, bool) { p->nextSubtitleLine(); })).tag =
        "subtitleLineNext";
    sep("&Subtitles");
    item("&Subtitles", utf8("Subtitles Earlier (−0.2 s)"), {K('Z')}, pl([](PlayerFrame *p, bool) { p->subtitleDelayDown(); }))
        .tag = "subtitleEarlier";
    item("&Subtitles", "Subtitles Later (+0.2 s)", {K('X'), K('Z', SHIFT)}, pl([](PlayerFrame *p, bool) { p->subtitleDelayUp(); }))
        .tag = "subtitleLater";
    item("&Subtitles", "Reset Subtitle Delay", {}, pl([](PlayerFrame *p, bool) { p->subtitleDelayReset(); })).tag =
        "subtitleDelayReset";
    sep("&Subtitles");
    item("&Subtitles", "Larger Text", {}, pl([](PlayerFrame *p, bool) { p->subtitleLarger(); }), C::Player, C::None).tag =
        "subtitleLarger";
    item("&Subtitles", "Smaller Text", {}, pl([](PlayerFrame *p, bool) { p->subtitleSmaller(); }), C::Player, C::None).tag =
        "subtitleSmaller";
    item("&Subtitles", "Reset Text Size", {}, pl([](PlayerFrame *p, bool) { p->subtitleSizeReset(); }), C::Player, C::None)
        .tag = "subtitleSizeReset";

    // Window
    item("&Window", "Minimize", {K('M', CMD)},
         [](const CommandTarget &t, bool) {
             if (platform::commandForSystemWindow(platform::WindowCommand::Minimize)) return;
             if (t.window) t.window->Iconize(true);
         },
         C::Window);
    item("&Window", "Zoom", {},
         [](const CommandTarget &t, bool) {
             if (platform::commandForSystemWindow(platform::WindowCommand::Zoom)) return;
             if (t.window && !t.window->IsFullScreen()) t.window->Maximize(!t.window->IsMaximized());
         },
         C::Window);
    sep("&Window");
    item("&Window", "Welcome Window", {K('1', CMD | SHIFT)}, app([] { App::get().showWelcome(); }), C::App);
#if defined(__WXOSX__)
    sep("&Window");
    item("&Window", "Bring All to Front", {}, app([] { App::get().bringAllToFront(); }), C::App);
#endif

    // Help
    item("&Help", "Keyboard && Mouse Shortcuts", helpKeys,
         [](const CommandTarget &t, bool) { App::get().showShortcuts(t.window); }, C::App);
    item("&Help", "&About TPlayer", {}, [](const CommandTarget &t, bool) { App::get().showAbout(t.window); }, C::App).stdId =
        wxID_ABOUT;

    for (size_t i = 0; i < v.size(); i++) v[i].id = v[i].stdId ? v[i].stdId : kBase + int(i);
    return v;
}

wxString plainTitle(const wxString &t) {
    wxString s = t;
    s.Replace("&&", "\x01");
    s.Replace("&", "");
    s.Replace("\x01", "&");
    return s;
}

} // namespace

const std::vector<Command> &table() {
    static const std::vector<Command> t = makeTable();
    return t;
}

const Command *byId(int id) {
    for (const Command &c : table())
        if (c.kind == Command::Item && c.id == id) return &c;
    return nullptr;
}

const Command *byTag(const wxString &tag) {
    for (const Command &c : table())
        if (c.tag == tag) return &c;
    return nullptr;
}

const Command *byTitle(const wxString &title) {
    wxString want = plainTitle(title);
    want.Replace("...", wxString::FromUTF8("…"));
    for (const Command &c : table()) {
        if (c.kind != Command::Item) continue;
        wxString t = plainTitle(c.title);
        wxString u = t;
        u.Replace("...", wxString::FromUTF8("…"));
        if (t == title || u == want) return &c;
    }
    // "Normal Size" for "Normal Size (100%)"
    for (const Command &c : table()) {
        if (c.kind != Command::Item) continue;
        wxString u = plainTitle(c.title);
        u.Replace("...", wxString::FromUTF8("…"));
        if (u.EndsWith(")") && u.Find(" (") != wxNOT_FOUND && u.BeforeLast('(').Trim() == want) return &c;
    }
    return nullptr;
}

KeySpec normalize(KeySpec k) {
    if (k.code >= 'a' && k.code <= 'z') k.code -= 'a' - 'A';
    if (int b = unshifted(k.code)) {
        k.code = b;
        k.mods |= SHIFT;
    }
    return k;
}

KeySpec fromEvent(const wxKeyEvent &e) {
    int code = e.GetKeyCode();
    if (code == WXK_NONE) code = int(e.GetUnicodeKey());
    switch (code) {
    case WXK_NUMPAD_ADD: code = '+'; break;
    case WXK_NUMPAD_SUBTRACT: code = '-'; break;
    case WXK_NUMPAD_DECIMAL: code = '.'; break;
    case WXK_NUMPAD_ENTER: code = WXK_RETURN; break;
    case WXK_NUMPAD_SPACE: code = WXK_SPACE; break;
    case WXK_NUMPAD_LEFT: code = WXK_LEFT; break;
    case WXK_NUMPAD_RIGHT: code = WXK_RIGHT; break;
    case WXK_NUMPAD_UP: code = WXK_UP; break;
    case WXK_NUMPAD_DOWN: code = WXK_DOWN; break;
    case WXK_NUMPAD_HOME: code = WXK_HOME; break;
    case WXK_NUMPAD_END: code = WXK_END; break;
    case WXK_NUMPAD_DELETE: code = WXK_DELETE; break;
    default:
        if (code >= WXK_NUMPAD0 && code <= WXK_NUMPAD9) code = '0' + (code - WXK_NUMPAD0);
        break;
    }
    int mods = e.GetModifiers() & (wxMOD_ALT | wxMOD_CONTROL | wxMOD_RAW_CONTROL | wxMOD_SHIFT);
    return normalize({mods, code});
}

bool parse(const wxString &s0, KeySpec &out) {
    wxString s = s0;
    s.Trim().Trim(false);
    if (s.empty()) return false;
    int mods = 0;
    // Modifiers are "Name+"; the key is what remains (which may itself be "+").
    for (;;) {
        int p = s.Find('+');
        if (p <= 0 || p == int(s.length()) - 1) break;
        wxString m = s.Left(size_t(p)).Lower();
        if (m == "ctrl" || m == "cmd") mods |= CMD;
        else if (m == "rawctrl") mods |= RAWCTRL;
        else if (m == "alt" || m == "option") mods |= ALT;
        else if (m == "shift") mods |= SHIFT;
        else break;
        s = s.Mid(size_t(p) + 1);
    }
    static const std::map<wxString, int> names = {
        {"space", WXK_SPACE}, {"left", WXK_LEFT}, {"right", WXK_RIGHT}, {"up", WXK_UP}, {"down", WXK_DOWN},
        {"home", WXK_HOME}, {"end", WXK_END}, {"backspace", WXK_BACK}, {"back", WXK_BACK}, {"delete", WXK_DELETE},
        {"del", WXK_DELETE}, {"esc", WXK_ESCAPE}, {"escape", WXK_ESCAPE}, {"return", WXK_RETURN}, {"enter", WXK_RETURN},
        {"tab", WXK_TAB}, {"pageup", WXK_PAGEUP}, {"pagedown", WXK_PAGEDOWN},
    };
    int code = 0;
    auto it = names.find(s.Lower());
    if (it != names.end()) code = it->second;
    else if (s.length() == 1) code = int(s[0].GetValue());
    else if ((s[0] == 'F' || s[0] == 'f') && s.Mid(1).IsNumber()) code = WXK_F1 + wxAtoi(s.Mid(1)) - 1;
    else return false;
    out = normalize({mods, code});
    return true;
}

const Command *match(const KeySpec &k) {
    auto find = [](const KeySpec &key) -> const Command * {
        for (const Command &c : table())
            for (const KeySpec &s : c.keys)
                if (normalize(s) == key) return &c;
        return nullptr;
    };
    if (const Command *c = find(k)) return c;
    if (k.mods & SHIFT)
        if (const Command *c = find({k.mods & ~SHIFT, k.code})) return c;
#if defined(__WXOSX__)
    // On macOS, ⌥ is ignored by keys without a ⌥ meaning of their own (⌥↑ seeks 1 s).
    // Not elsewhere: Alt + letter opens the menus there.
    if ((k.mods & ALT) && !(k.mods & (CMD | RAWCTRL))) {
        const int m = k.mods & ~ALT;
        if (const Command *c = find({m, k.code})) return c;
        if (m & SHIFT) return find({m & ~SHIFT, k.code});
    }
#endif
    return nullptr;
}

wxString label(const KeySpec &k) {
    wxString key;
    switch (k.code) {
#if defined(__WXOSX__)
    case WXK_LEFT: key = utf8("←"); break;
    case WXK_RIGHT: key = utf8("→"); break;
    case WXK_UP: key = utf8("↑"); break;
    case WXK_DOWN: key = utf8("↓"); break;
    case WXK_BACK: key = utf8("⌫"); break;
    case WXK_DELETE: key = utf8("⌦"); break;
#else
    case WXK_LEFT: key = "Left"; break;
    case WXK_RIGHT: key = "Right"; break;
    case WXK_UP: key = "Up"; break;
    case WXK_DOWN: key = "Down"; break;
    case WXK_BACK: key = "Backspace"; break;
    case WXK_DELETE: key = "Delete"; break;
#endif
    case WXK_SPACE: key = "Space"; break;
    case WXK_HOME: key = "Home"; break;
    case WXK_END: key = "End"; break;
    case WXK_ESCAPE: key = "Esc"; break;
    default:
        if (k.code >= WXK_F1 && k.code <= WXK_F24) key = wxString::Format("F%d", k.code - WXK_F1 + 1);
        else key = wxString(wxUniChar(k.code));
        break;
    }
#if defined(__WXOSX__)
    wxString m;
    if (k.mods & RAWCTRL) m += utf8("⌃");
    if (k.mods & ALT) m += utf8("⌥");
    if (k.mods & SHIFT) m += utf8("⇧");
    if (k.mods & CMD) m += utf8("⌘");
    return m + key;
#else
    wxString m;
    if (k.mods & CMD) m += "Ctrl+";
    if (k.mods & ALT) m += "Alt+";
    if (k.mods & SHIFT) m += "Shift+";
    return m + key;
#endif
}

wxString helpText() {
    wxString out, menu;
    for (const Command &c : table()) {
        if (c.kind != Command::Item || c.keys.empty()) continue;
        if (c.menu != menu) {
            menu = c.menu;
            if (!out.empty()) out += "\n";
            out += plainTitle(menu).Upper() + "\n";
        }
        wxString keys;
        for (const KeySpec &k : c.keys) {
            if (!keys.empty()) keys += " / ";
            keys += label(k);
        }
        wxString title = plainTitle(c.title);
        title.Replace("...", wxString::FromUTF8("…"));
        out += wxString::Format("  %-18s %s\n", keys, title);
    }
#if defined(__WXOSX__)
    const char *zoomMods = "⌥- or ⌘-scroll, pinch";
#else
    const char *zoomMods = "Ctrl- or Alt-scroll, pinch";
#endif
    // How the keys behave.
    out += "\nNOTES\n";
    out += "  Hold . or , to step frame by frame continuously.\n";
    out += wxString::Format("  %s / %s skip repeated pictures (the next changed frame).\n", label({SHIFT, WXK_RIGHT}),
                            label({SHIFT, WXK_LEFT}));
    out += wxString::FromUTF8("  J / L again: faster (up to 16×).\n");
    out += wxString::Format("  %s accepts a frame number, a time like 1:23.456, or seconds like 83.4s.\n",
                            label({CMD, 'J'}));
    out += "  Esc exits full screen.\n";
    out += "\nMOUSE\n";
    out += "  Click              Play / pause (Settings: Click on video)\n";
    out += "  Double-click       Full screen\n";
    out += "  Drag               Move window (pan when zoomed)\n";
    out += "  Scroll             Step frames (pan when zoomed)\n";
    out += wxString::Format("  %-18s Zoom\n", utf8(zoomMods));
    out += "  Drop a subtitle file on the video to load it.\n";
    out += "  The controller can be dragged; click its labels to switch frame / time and total / remaining.\n";
    return out;
}

bool canRun(const Command &c, const CommandTarget &t) {
    if (c.kind != Command::Item || !c.run) return false;
    switch (c.scope) {
    case Command::App: return true;
    case Command::Window: return t.window != nullptr || t.player != nullptr;
    case Command::Player:
        if (!t.player) return false;
        if (c.need == Command::Video) return t.player->isLoaded();
        if (c.need == Command::Audio) return t.player->hasAudio();
        return true;
    }
    return false;
}

bool run(const Command &c, const CommandTarget &t, bool repeat) {
    if (!canRun(c, t)) return false;
    c.run(t, repeat);
    return true;
}

wxMenuBar *buildMenuBar(bool forPlayer) {
#if defined(__WXOSX__)
    wxMenuBar::SetAutoWindowMenu(false); // ours has Welcome Window
#endif
    auto *mb = new wxMenuBar();
    std::map<wxString, wxMenu *> menus;
    std::vector<std::pair<wxString, wxMenu *>> order;
    for (const Command &c : table()) {
        wxMenu *&m = menus[c.menu];
        if (!m) {
            m = new wxMenu();
            order.emplace_back(c.menu, m);
        }
        if (c.kind == Command::Separator) {
            m->AppendSeparator();
            continue;
        }
        if (c.kind == Command::Submenu) {
            auto *s = new wxMenu();
            if (c.tag == "recent") App::get().fillRecentMenu(s);
            else s->Append(wxID_ANY, c.tag == "audioTracks" ? "No Audio" : "No Subtitles")->Enable(false);
            m->AppendSubMenu(s, c.title)->Enable(forPlayer || c.tag == "recent");
            continue;
        }
        wxString title = c.title;
        title.Replace("...", wxString::FromUTF8("…"));
        wxMenuItem *it = m->Append(c.id, title, wxEmptyString, c.checkable ? wxITEM_CHECK : wxITEM_NORMAL);
        if (!c.keys.empty()) {
            // Menus show the first key; ⌘ / Ctrl alternatives also work as accelerators. Plain keys are
            // handled by the player window itself (key repeat), the menus only list them.
            auto entry = [](const KeySpec &k0) {
#if defined(__WXOSX__)
                KeySpec k = k0; // macOS menus show shifted characters as they are ("}")
#else
                KeySpec k = normalize(k0);
#endif
                int flags = 0;
                if (k.mods & CMD) flags |= wxACCEL_CMD;
#if defined(__WXOSX__)
                if (k.mods & RAWCTRL) flags |= wxACCEL_RAW_CTRL;
#endif
                if (k.mods & ALT) flags |= wxACCEL_ALT;
                if (k.mods & SHIFT) flags |= wxACCEL_SHIFT;
                return wxAcceleratorEntry(flags, k.code, 0);
            };
            wxAcceleratorEntry first = entry(c.keys[0]);
            it->SetAccel(&first);
            for (size_t i = 1; i < c.keys.size(); i++)
                if (c.keys[i].mods & (CMD | RAWCTRL)) it->AddExtraAccel(entry(c.keys[i]));
        }
        if (!forPlayer && c.scope == Command::Player) it->Enable(false);
    }
    for (auto &[title, menu] : order) mb->Append(menu, title);
    return mb;
}

} // namespace tp::commands
