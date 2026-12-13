// Linux (GTK) services: window drag, aspect ratio hints, file reveal, memory pressure.
#include <gtk/gtk.h>

#include <wx/app.h>
#include <wx/bitmap.h>
#include <wx/choice.h>
#include <wx/clipbrd.h>
#include <wx/dataobj.h>
#include <wx/stattext.h>
#include <wx/filename.h>
#include <wx/filesys.h>
#include <wx/image.h>
#include <wx/timer.h>
#include <wx/toplevel.h>
#include <wx/utils.h>

#include <algorithm>
#include <fstream>
#include <string>

#include "Platform.h"

namespace tp::platform {

void initialize(std::function<void(const std::vector<wxString> &)>) {}

void setUpPlayerWindow(wxTopLevelWindow *) {}
void setTitlebarAlpha(wxTopLevelWindow *, double) {}
int titlebarOverlayHeight(wxTopLevelWindow *) { return 0; }

void setContentAspectRatio(wxTopLevelWindow *w, double width, double height) {
    if (!w) return;
    GtkWidget *widget = w->m_widget;
    if (!widget || !GTK_IS_WINDOW(widget)) return;
    GdkGeometry g{};
    if (width > 0 && height > 0) {
        g.min_aspect = g.max_aspect = width / height;
        gtk_window_set_geometry_hints(GTK_WINDOW(widget), nullptr, &g, GDK_HINT_ASPECT);
    } else {
        gtk_window_set_geometry_hints(GTK_WINDOW(widget), nullptr, &g, GdkWindowHints(0));
    }
}

void setUpWelcomeWindow(wxTopLevelWindow *) {}

std::optional<std::vector<wxString>> chooseFilesAndFolders(wxWindow *, const wxString &) { return std::nullopt; }

void updateWindowsMenu() {}

bool beginWindowDrag(wxTopLevelWindow *w) {
    if (!w || w->IsFullScreen()) return false;
    GtkWidget *widget = w->m_widget;
    if (!widget || !GTK_IS_WINDOW(widget)) return false;
    GdkDisplay *display = gtk_widget_get_display(widget);
    GdkSeat *seat = gdk_display_get_default_seat(display);
    GdkDevice *pointer = seat ? gdk_seat_get_pointer(seat) : nullptr;
    if (!pointer) return false;
    gint x = 0, y = 0;
    gdk_device_get_position(pointer, nullptr, &x, &y);
    gtk_window_begin_move_drag(GTK_WINDOW(widget), 1, x, y, GDK_CURRENT_TIME);
    return true;
}

void revealInFileManager(const std::vector<wxString> &paths) {
    if (paths.empty()) return;
    // The freedesktop file manager interface selects the files; otherwise open the folder.
    wxString uris = "[";
    for (const wxString &p : paths) {
        wxString url = wxFileSystem::FileNameToURL(wxFileName(p));
        url.Replace("'", "%27");
        uris << (uris.size() > 1 ? ", " : "") << "'" << url << "'";
    }
    uris << "]";
    std::vector<wxString> args = {"gdbus", "call", "--session", "--dest", "org.freedesktop.FileManager1",
                                  "--object-path", "/org/freedesktop/FileManager1",
                                  "--method", "org.freedesktop.FileManager1.ShowItems", uris, ""};
    std::vector<const wchar_t *> argv;
    for (const wxString &a : args) argv.push_back(a.wc_str());
    argv.push_back(nullptr);
    if (wxExecute(argv.data(), wxEXEC_SYNC | wxEXEC_HIDE_CONSOLE) != 0)
        wxLaunchDefaultApplication(wxFileName(paths.front()).GetPath());
}

bool copyImageToClipboard(const RGBImage &img) {
    if (img.empty()) return false;
    wxImage im(img.width, img.height, false);
    unsigned char *d = im.GetData();
    const size_t n = size_t(img.width) * size_t(img.height);
    if (img.sixteenBit) {
        for (size_t i = 0; i < n * 3; i++) d[i] = img.data[i * 2];
    } else {
        std::copy(img.data.begin(), img.data.begin() + long(n * 3), d);
    }
    if (!wxTheClipboard->Open()) return false;
    wxTheClipboard->SetData(new wxBitmapDataObject(wxBitmap(im)));
    wxTheClipboard->Close();
    return true;
}

void noteRecentDocument(const wxString &path) {
    GtkRecentManager *m = gtk_recent_manager_get_default();
    std::string uri = "file://" + std::string(path.utf8_str());
    gtk_recent_manager_add_item(m, uri.c_str());
}
std::vector<wxString> systemRecentDocuments() { return {}; }
void clearSystemRecentDocuments() {}

double doubleClickInterval() {
    gint ms = 400;
    if (GtkSettings *s = gtk_settings_get_default()) g_object_get(s, "gtk-double-click-time", &ms, nullptr);
    return ms / 1000.0;
}

void hideCursorUntilMouseMoves() {}
ScrollInfo currentScrollEvent() { return {}; }

namespace {
class PressureTimer : public wxTimer {
public:
    explicit PressureTimer(std::function<void(double)> f) : f_(std::move(f)) {}
    void Notify() override {
        long total = 0, avail = -1;
        std::ifstream in("/proc/meminfo");
        std::string key;
        long value;
        std::string unit;
        while (in >> key >> value >> unit) {
            if (key == "MemTotal:") total = value;
            else if (key == "MemAvailable:") avail = value;
        }
        if (total <= 0 || avail < 0) return;
        double free = double(avail) / double(total);
        double factor = free < 0.05 ? 0.25 : free < 0.10 ? 0.5 : 1;
        if (factor != last_) {
            last_ = factor;
            f_(factor);
        }
    }

private:
    std::function<void(double)> f_;
    double last_ = 1;
};
} // namespace

void startMemoryPressureMonitor(std::function<void(double)> f) {
    static PressureTimer *t = nullptr;
    if (t) return;
    t = new PressureTimer(std::move(f));
    t->Start(2000);
}

void arrangeInFront() {
    for (wxWindow *w : wxTopLevelWindows)
        if (w->IsShown()) w->Raise();
}

void activateApp() {
    for (wxWindow *w : wxTopLevelWindows) {
        auto *t = dynamic_cast<wxTopLevelWindow *>(w);
        if (!t || !t->IsShown()) continue;
        if (GtkWidget *widget = t->m_widget; widget && GTK_IS_WINDOW(widget))
            gtk_window_present_with_time(GTK_WINDOW(widget), GDK_CURRENT_TIME);
        if (t->IsActive()) break;
    }
}

bool commandForSystemWindow(WindowCommand) { return false; } // every window is a toolkit window

void setWindowFrame(wxTopLevelWindow *w, const wxRect &r, bool) { w->SetSize(r); }

bool showStandardAboutPanel(const wxString &) { return false; }

void setChoiceItemTooltips(wxChoice *c, const std::vector<wxString> &tips) {
    // GTK combo boxes have no per-item tooltips: the control's tooltip shows the selection in full.
    if (!c) return;
    int i = c->GetSelection();
    wxString tip = i >= 0 && size_t(i) < tips.size() ? tips[size_t(i)] : wxString();
    if (tip.empty()) c->UnsetToolTip();
    else c->SetToolTip(tip);
}

bool makeLabelSelectable(wxStaticText *label) {
    GtkWidget *w = label ? label->m_widget : nullptr;
    if (!w || !GTK_IS_LABEL(w)) return false;
    gtk_label_set_selectable(GTK_LABEL(w), TRUE);
    return true;
}

bool copySelectedLabelText(wxTopLevelWindow *w) {
    // The focused selectable GtkLabel, if it has a selection (a label keeps its selection after
    // losing focus; then the copy is the frame's again).
    std::function<bool(wxWindow *)> find = [&](wxWindow *p) {
        if (auto *l = dynamic_cast<wxStaticText *>(p)) {
            GtkWidget *g = l->m_widget;
            gint a = 0, b = 0;
            if (g && GTK_IS_LABEL(g) && gtk_widget_has_focus(g) && gtk_label_get_selectable(GTK_LABEL(g)) &&
                gtk_label_get_selection_bounds(GTK_LABEL(g), &a, &b) && b > a) {
                wxString text = wxString::FromUTF8(gtk_label_get_text(GTK_LABEL(g)));
                if (wxTheClipboard->Open()) {
                    wxTheClipboard->SetData(new wxTextDataObject(text.Mid(size_t(a), size_t(b - a))));
                    wxTheClipboard->Close();
                }
                return true;
            }
        }
        for (wxWindow *c : p->GetChildren())
            if (find(c)) return true;
        return false;
    };
    return w && find(w);
}

void setAccessibleItems(wxWindow *, std::vector<AccessibleItem>) {} // wxGTK has no accessibility API

} // namespace tp::platform
