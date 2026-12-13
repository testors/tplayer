#pragma once
// Right-hand "Frame Info" sidebar: everything an analyst needs about the current frame, the pixel
// under the pointer, the view, subtitles, the cache and the file. It docks next to the video (the
// picture is never covered) and slides in and out.

#include <wx/panel.h>

#include <functional>
#include <map>
#include <vector>

class wxChoice;
class wxStaticText;
class wxTextCtrl;
class wxScrolledWindow;
class wxFlexGridSizer;
class wxSizerItem;

namespace tp {

class SegmentedControl;

class InfoSidebar : public wxPanel {
public:
    static constexpr int kWidth = 300; // DIP

    explicit InfoSidebar(wxWindow *parent);

    std::function<void(const wxString &)> onJump;
    std::function<void(int)> onZoom; // 0 fit, 1 = 100%, 2 = 200%, 4 = 400%, 8 = 800%
    std::function<void()> onClose;
    std::function<void()> onEndEditing;
    /// Subtitle track picked in the popup (-1 = off).
    std::function<void(int)> onSubtitleTrack;
    /// Text of all rows (Copy All).
    std::function<void(const wxString &)> onCopied;
    /// The mouse moved over the sidebar.
    std::function<void()> onMouseActivity;

    void set(const wxString &key, const wxString &value);
    wxString value(const wxString &key) const;
    void setFrame(const wxString &number, const wxString &total);
    void setZoom(bool fit, double scale);
    /// "Off" followed by the tracks.
    void setSubtitleTracks(const std::vector<wxString> &titles, int selected);
    void focusFrameField();
    /// Space above the header (a title bar floating over the window content).
    void setTopInset(int px);
    wxTextCtrl *frameField() const { return frameField_; }
    bool isEditing() const;
    /// All rows as "Key: value" lines.
    wxString allText() const;

private:
    void addSection(const wxString &title);
    void addRow(const wxString &key, wxWindow *view = nullptr);
    void showMenu(const wxString &key);

    wxScrolledWindow *scroll_ = nullptr;
    wxSizerItem *topInset_ = nullptr;
    wxWindow *body_ = nullptr;
    wxFlexGridSizer *grid_ = nullptr;
    wxTextCtrl *frameField_ = nullptr;
    wxStaticText *total_ = nullptr;
    SegmentedControl *zoom_ = nullptr;
    wxChoice *subtitles_ = nullptr;
    std::vector<wxString> subtitleTips_;
    std::map<wxString, wxStaticText *> values_;
    std::vector<wxString> order_;
    std::map<wxString, wxString> full_;
};

} // namespace tp
