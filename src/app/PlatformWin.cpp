// Windows services: Explorer context menu, window drag, file reveal, memory pressure.
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <wx/access.h>
#include <wx/app.h>
#include <wx/bitmap.h>
#include <wx/choice.h>
#include <wx/stattext.h>
#include <wx/clipbrd.h>
#include <wx/image.h>
#include <wx/msw/registry.h>
#include <wx/stdpaths.h>
#include <wx/timer.h>
#include <wx/toplevel.h>

#include "Platform.h"

namespace tp::platform {

void initialize(std::function<void(const std::vector<wxString> &)>) {}

void setUpPlayerWindow(wxTopLevelWindow *) {}
void setTitlebarAlpha(wxTopLevelWindow *, double) {}
int titlebarOverlayHeight(wxTopLevelWindow *) { return 0; }
// PlayerFrame keeps the aspect ratio itself (WM_SIZING).
void setContentAspectRatio(wxTopLevelWindow *, double, double) {}

void setUpWelcomeWindow(wxTopLevelWindow *) {}

std::optional<std::vector<wxString>> chooseFilesAndFolders(wxWindow *, const wxString &) { return std::nullopt; }

void updateWindowsMenu() {}

bool beginWindowDrag(wxTopLevelWindow *w) {
    if (!w || w->IsFullScreen() || w->IsMaximized()) return false;
    ReleaseCapture();
    SendMessage(HWND(w->GetHWND()), WM_NCLBUTTONDOWN, HTCAPTION, 0);
    return true;
}

void revealInFileManager(const std::vector<wxString> &paths) {
    if (paths.empty()) return;
    // Selects the items in one Explorer window (all from the same folder in practice).
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::vector<PIDLIST_ABSOLUTE> items;
    PIDLIST_ABSOLUTE folder = nullptr;
    wxString dir = paths.front().BeforeLast('\\');
    if (SHParseDisplayName(dir.wc_str(), nullptr, &folder, 0, nullptr) == S_OK) {
        for (const wxString &p : paths) {
            PIDLIST_ABSOLUTE item = nullptr;
            if (SHParseDisplayName(p.wc_str(), nullptr, &item, 0, nullptr) == S_OK) items.push_back(item);
        }
        SHOpenFolderAndSelectItems(folder, UINT(items.size()), (LPCITEMIDLIST *)items.data(), 0);
        for (auto i : items) CoTaskMemFree(i);
        CoTaskMemFree(folder);
    } else {
        ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + paths.front().ToStdWstring() + L"\"").c_str(),
                      nullptr, SW_SHOWNORMAL);
    }
}

bool copyImageToClipboard(const RGBImage &img) {
    if (img.empty()) return false;
    wxImage im(img.width, img.height, false);
    unsigned char *d = im.GetData();
    const size_t n = size_t(img.width) * size_t(img.height);
    if (img.sixteenBit) {
        for (size_t i = 0; i < n * 3; i++) d[i] = img.data[i * 2]; // big endian: high byte first
    } else {
        memcpy(d, img.data.data(), n * 3);
    }
    if (!wxTheClipboard->Open()) return false;
    wxTheClipboard->SetData(new wxBitmapDataObject(wxBitmap(im)));
    wxTheClipboard->Close();
    return true;
}

void noteRecentDocument(const wxString &path) { SHAddToRecentDocs(SHARD_PATHW, path.wc_str()); }
std::vector<wxString> systemRecentDocuments() { return {}; }
void clearSystemRecentDocuments() {}

double doubleClickInterval() { return GetDoubleClickTime() / 1000.0; }
void hideCursorUntilMouseMoves() {}
ScrollInfo currentScrollEvent() { return {}; }

namespace {
class PressureTimer : public wxTimer {
public:
    explicit PressureTimer(std::function<void(double)> f) : f_(std::move(f)) {
        low_ = CreateMemoryResourceNotification(LowMemoryResourceNotification);
    }
    void Notify() override {
        BOOL low = FALSE;
        double factor = 1;
        if (low_ && QueryMemoryResourceNotification(low_, &low) && low) factor = 0.5;
        MEMORYSTATUSEX m{};
        m.dwLength = sizeof m;
        if (GlobalMemoryStatusEx(&m) && m.dwMemoryLoad >= 95) factor = 0.25;
        if (factor != last_) {
            last_ = factor;
            f_(factor);
        }
    }

private:
    std::function<void(double)> f_;
    HANDLE low_ = nullptr;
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
    // The front window of this app (Windows lets a process take the foreground when the sender allowed it,
    // see App's single-instance forwarding).
    wxWindow *a = wxTheApp ? wxTheApp->GetTopWindow() : nullptr;
    for (wxWindow *w : wxTopLevelWindows)
        if (auto *t = dynamic_cast<wxTopLevelWindow *>(w); t && t->IsShown() && t->IsActive()) a = t;
    if (!a) {
        for (wxWindow *w : wxTopLevelWindows)
            if (w->IsShown()) a = w;
    }
    if (!a) return;
    HWND h = HWND(a->GetHWND());
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    SetForegroundWindow(h);
}

bool commandForSystemWindow(WindowCommand) { return false; } // every window is a toolkit window

void setWindowFrame(wxTopLevelWindow *w, const wxRect &r, bool) { w->SetSize(r); }

bool showStandardAboutPanel(const wxString &) { return false; }

void setChoiceItemTooltips(wxChoice *c, const std::vector<wxString> &tips) {
    // Native combo boxes have no per-item tooltips: the control's tooltip shows the selection in full.
    if (!c) return;
    int i = c->GetSelection();
    wxString tip = i >= 0 && size_t(i) < tips.size() ? tips[size_t(i)] : wxString();
    if (tip.empty()) c->UnsetToolTip();
    else c->SetToolTip(tip);
}

bool makeLabelSelectable(wxStaticText *) { return false; }
bool copySelectedLabelText(wxTopLevelWindow *) { return false; }

#if wxUSE_ACCESSIBILITY
namespace {
/// Screen-reader view of controls drawn in a window: child ids 1...n are the items.
class DrawnControlsAccessible : public wxAccessible {
public:
    DrawnControlsAccessible(wxWindow *w, std::vector<AccessibleItem> items) : wxAccessible(w), items_(std::move(items)) {}

    wxAccStatus GetChildCount(int *count) override {
        *count = int(items_.size());
        return wxACC_OK;
    }
    wxAccStatus GetChild(int childId, wxAccessible **child) override {
        *child = nullptr; // simple elements
        return childId >= 0 && childId <= int(items_.size()) ? wxACC_OK : wxACC_FAIL;
    }
    wxAccStatus GetParent(wxAccessible **) override { return wxACC_NOT_IMPLEMENTED; }
    wxAccStatus GetLocation(wxRect &rect, int elementId) override {
        const AccessibleItem *i = item(elementId);
        if (!i) return wxACC_NOT_IMPLEMENTED;
        std::optional<wxRect> r = i->rect ? i->rect() : std::nullopt;
        if (!r) return wxACC_FAIL;
        rect = wxRect(GetWindow()->ClientToScreen(r->GetTopLeft()), r->GetSize());
        return wxACC_OK;
    }
    wxAccStatus HitTest(const wxPoint &pt, int *childId, wxAccessible **childObject) override {
        wxPoint p = GetWindow()->ScreenToClient(pt);
        *childObject = nullptr;
        for (size_t k = 0; k < items_.size(); k++) {
            std::optional<wxRect> r = items_[k].rect ? items_[k].rect() : std::nullopt;
            if (r && r->Contains(p)) {
                *childId = int(k) + 1;
                return wxACC_OK;
            }
        }
        *childId = 0;
        return wxACC_OK;
    }
    wxAccStatus GetName(int childId, wxString *name) override {
        const AccessibleItem *i = item(childId);
        if (!i) return wxACC_NOT_IMPLEMENTED;
        *name = i->label ? i->label() : wxString();
        return wxACC_OK;
    }
    wxAccStatus GetValue(int childId, wxString *value) override {
        const AccessibleItem *i = item(childId);
        if (!i) return wxACC_NOT_IMPLEMENTED;
        *value = i->value ? i->value() : wxString();
        return wxACC_OK;
    }
    wxAccStatus GetRole(int childId, wxAccRole *role) override {
        const AccessibleItem *i = item(childId);
        if (!i) return wxACC_NOT_IMPLEMENTED;
        switch (i->role) {
        case AccessibleItem::Button: *role = wxROLE_SYSTEM_PUSHBUTTON; break;
        case AccessibleItem::Slider: *role = wxROLE_SYSTEM_SLIDER; break;
        case AccessibleItem::Text: *role = wxROLE_SYSTEM_STATICTEXT; break;
        case AccessibleItem::PopUp: *role = wxROLE_SYSTEM_BUTTONMENU; break;
        case AccessibleItem::Radio: *role = wxROLE_SYSTEM_RADIOBUTTON; break;
        }
        return wxACC_OK;
    }
    wxAccStatus GetState(int childId, long *state) override {
        const AccessibleItem *i = item(childId);
        if (!i) return wxACC_NOT_IMPLEMENTED;
        long s = 0;
        if (i->enabled && !i->enabled()) s |= wxACC_STATE_SYSTEM_UNAVAILABLE;
        if (i->selected && i->selected()) s |= wxACC_STATE_SYSTEM_CHECKED | wxACC_STATE_SYSTEM_SELECTED;
        if (!i->rect || !i->rect()) s |= wxACC_STATE_SYSTEM_INVISIBLE;
        *state = s;
        return wxACC_OK;
    }
    wxAccStatus GetDefaultAction(int childId, wxString *action) override {
        const AccessibleItem *i = item(childId);
        if (!i) return wxACC_NOT_IMPLEMENTED;
        *action = i->press ? wxString("Press") : wxString();
        return wxACC_OK;
    }
    wxAccStatus DoDefaultAction(int childId) override {
        const AccessibleItem *i = item(childId);
        if (!i) return wxACC_NOT_IMPLEMENTED;
        if (!i->press || (i->enabled && !i->enabled())) return wxACC_FAIL;
        auto press = i->press;
        wxTheApp->CallAfter([press] { press(); });
        return wxACC_OK;
    }

private:
    const AccessibleItem *item(int id) const { return id >= 1 && id <= int(items_.size()) ? &items_[size_t(id - 1)] : nullptr; }
    std::vector<AccessibleItem> items_;
};
} // namespace
#endif

void setAccessibleItems(wxWindow *w, std::vector<AccessibleItem> items) {
#if wxUSE_ACCESSIBILITY
    if (w) w->SetAccessible(new DrawnControlsAccessible(w, std::move(items)));
#else
    (void)w;
    (void)items;
#endif
}

static const wchar_t *kVideoKey = L"Software\\Classes\\SystemFileAssociations\\video\\shell\\TPlayer.Encode";
static const wchar_t *kDirKey = L"Software\\Classes\\Directory\\shell\\TPlayer.Encode";

bool explorerMenuInstalled() {
    wxRegKey k(wxRegKey::HKCU, kVideoKey);
    return k.Exists();
}

void setExplorerMenu(bool on) {
    wxString exe = wxStandardPaths::Get().GetExecutablePath();
    for (const wchar_t *path : {kVideoKey, kDirKey}) {
        wxRegKey k(wxRegKey::HKCU, path);
        if (!on) {
            if (k.Exists()) k.DeleteSelf();
            continue;
        }
        k.Create();
        k.SetValue(wxString(), wxString::FromUTF8("Encode with TPlayer"));
        k.SetValue("Icon", exe);
        k.SetValue("MultiSelectModel", "Player");
        wxRegKey cmd(wxRegKey::HKCU, wxString(path) + "\\command");
        cmd.Create();
        cmd.SetValue(wxString(), wxString::Format("\"%s\" --encode \"%%1\"", exe));
    }
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

} // namespace tp::platform
