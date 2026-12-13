#include "Sidebar.h"

#include <wx/choice.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/scrolwin.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <cmath>
#include <memory>

#include "Platform.h"
#include "Theme.h"

namespace tp {

/// Small segmented picker (Fit 1× 2× 4× 8×) that never takes the keyboard focus.
class SegmentedControl : public wxWindow {
public:
    SegmentedControl(wxWindow *parent, std::vector<wxString> labels)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE), labels_(std::move(labels)) {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(FromDIP(wxSize(180, 22)));
        Bind(wxEVT_PAINT, &SegmentedControl::paint, this);
        // Screen readers: one radio button per segment.
        std::vector<platform::AccessibleItem> items;
        for (int i = 0; i < int(labels_.size()); i++) {
            platform::AccessibleItem a;
            a.role = platform::AccessibleItem::Radio;
            a.label = [this, i] { return "Zoom " + labels_[size_t(i)]; };
            a.selected = [this, i] { return selected_ == i; };
            a.rect = [this, i]() -> std::optional<wxRect> {
                wxSize s = GetClientSize();
                int n = int(labels_.size()), x0 = s.x * i / n, x1 = s.x * (i + 1) / n;
                return wxRect(x0, 0, x1 - x0, s.y);
            };
            a.press = [this, i] {
                selected_ = i;
                Refresh();
                if (onPick) onPick(i);
            };
            items.push_back(std::move(a));
        }
        platform::setAccessibleItems(this, std::move(items));
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent &e) {
            int i = std::clamp(int(e.GetX() * int(labels_.size()) / std::max(1, GetClientSize().x)), 0,
                               int(labels_.size()) - 1);
            selected_ = i;
            Refresh();
            if (onPick) onPick(i);
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent &e) {
            e.Skip();
            int i = std::clamp(int(e.GetX() * int(labels_.size()) / std::max(1, GetClientSize().x)), 0,
                               int(labels_.size()) - 1);
            if (i != hover_) {
                hover_ = i;
                Refresh();
            }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent &) {
            hover_ = -1;
            Refresh();
        });
    }
    bool AcceptsFocus() const override { return false; }
    bool AcceptsFocusFromKeyboard() const override { return false; }
    void setSelected(int i) {
        if (i != selected_) {
            selected_ = i;
            Refresh();
        }
    }
    std::function<void(int)> onPick;

private:
    void paint(wxPaintEvent &) {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(dc));
        if (!gc) return;
        wxSize s = GetClientSize();
        double w = s.x, h = s.y, n = double(labels_.size()), r = FromDIP(5);
        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(255, 255, 255, 40)).Width(1)));
        gc->SetBrush(wxBrush(wxColour(255, 255, 255, 18)));
        gc->DrawRoundedRectangle(0.5, 0.5, w - 1, h - 1, r);
        for (int i = 0; i < int(labels_.size()); i++) {
            double x0 = std::round(w * i / n), x1 = std::round(w * (i + 1) / n);
            if (i == selected_) {
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(theme::accent()));
                gc->DrawRoundedRectangle(x0 + 1.5, 1.5, x1 - x0 - 3, h - 3, r - 1);
            } else if (i == hover_) {
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(wxColour(255, 255, 255, 25)));
                gc->DrawRoundedRectangle(x0 + 1.5, 1.5, x1 - x0 - 3, h - 3, r - 1);
            }
            if (i > 0 && i != selected_ && i - 1 != selected_) {
                gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(255, 255, 255, 40)).Width(1)));
                gc->StrokeLine(x0 + 0.5, 5, x0 + 0.5, h - 5);
            }
            gc->SetFont(theme::font(11), wxColour(255, 255, 255, i == selected_ ? 255 : 220));
            double tw = 0, th = 0;
            gc->GetTextExtent(labels_[size_t(i)], &tw, &th);
            gc->DrawText(labels_[size_t(i)], x0 + (x1 - x0 - tw) / 2, (h - th) / 2);
        }
    }

    std::vector<wxString> labels_;
    int selected_ = 0, hover_ = -1;
};

InfoSidebar::InfoSidebar(wxWindow *parent) : wxPanel(parent, wxID_ANY) {
    SetBackgroundColour(theme::sidebarBackground());
    SetForegroundColour(*wxWHITE);
    auto *outer = new wxBoxSizer(wxVERTICAL);
    topInset_ = outer->AddSpacer(0);

    // Header: title and close button
    auto *header = new wxBoxSizer(wxHORIZONTAL);
    auto *title = new wxStaticText(this, wxID_ANY, "Frame Info");
    title->SetFont(theme::font(13, true));
    title->SetForegroundColour(*wxWHITE);
    auto *close = new wxStaticText(this, wxID_ANY, wxString::FromUTF8("✕"));
    close->SetFont(theme::font(12));
    close->SetForegroundColour(theme::grey(0.7)); // opaque: Windows labels ignore alpha
    close->SetCursor(wxCursor(wxCURSOR_HAND));
#if defined(__WXOSX__)
    close->SetToolTip(wxString::FromUTF8("Close (⌘I)"));
#else
    close->SetToolTip("Close (Ctrl+I)");
#endif
    close->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent &) {
        if (onClose) onClose();
    });
    header->Add(title, 1, wxALIGN_CENTER_VERTICAL);
    header->Add(close, 0, wxALIGN_CENTER_VERTICAL);
    outer->Add(header, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(14));
    outer->AddSpacer(FromDIP(6));

    scroll_ = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxVSCROLL | wxBORDER_NONE);
    scroll_->SetBackgroundColour(theme::sidebarBackground());
    scroll_->SetScrollRate(0, FromDIP(10));
    body_ = scroll_;
    grid_ = new wxFlexGridSizer(2, FromDIP(5), FromDIP(10));
    grid_->AddGrowableCol(1, 1);

    // Frame number field
    auto *frameRow = new wxPanel(body_);
    frameRow->SetBackgroundColour(theme::sidebarBackground());
    auto *fr = new wxBoxSizer(wxHORIZONTAL);
    frameField_ = new wxTextCtrl(frameRow, wxID_ANY, "", wxDefaultPosition, wxSize(frameRow->FromDIP(90), -1),
                                 wxTE_PROCESS_ENTER | wxTE_RIGHT);
    frameField_->SetFont(theme::monoFont(13, true));
    frameField_->SetToolTip("Frame number, or a time such as 1:23.456 or 83.4s");
    frameField_->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent &) {
        wxString t = frameField_->GetValue();
        if (onJump) onJump(t);
        if (onEndEditing) onEndEditing();
    });
    total_ = new wxStaticText(frameRow, wxID_ANY, "");
    total_->SetFont(theme::monoFont(12));
    total_->SetForegroundColour(theme::grey(0.55)); // opaque: Windows labels ignore alpha
    fr->Add(frameField_, 0, wxALIGN_CENTER_VERTICAL);
    fr->AddSpacer(frameRow->FromDIP(6));
    fr->Add(total_, 1, wxALIGN_CENTER_VERTICAL);
    frameRow->SetSizer(fr);

    zoom_ = new SegmentedControl(body_, {"Fit", wxString::FromUTF8("1×"), wxString::FromUTF8("2×"),
                                         wxString::FromUTF8("4×"), wxString::FromUTF8("8×")});
    zoom_->SetToolTip(wxString::FromUTF8("1× = one video pixel per screen pixel"));
    zoom_->onPick = [this](int i) {
        static const int z[] = {0, 1, 2, 4, 8};
        if (onZoom) onZoom(z[std::clamp(i, 0, 4)]);
    };

    subtitles_ = new wxChoice(body_, wxID_ANY);
    subtitles_->SetFont(theme::font(11));
    subtitles_->SetMaxSize(wxSize(FromDIP(190), -1));
    subtitles_->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) {
        int i = subtitles_->GetSelection();
        platform::setChoiceItemTooltips(subtitles_, subtitleTips_); // Windows / Linux: the selection's
        if (onSubtitleTrack) onSubtitleTrack(i > 0 ? i - 1 : -1);
    });
    setSubtitleTracks({}, -1);

    addSection("FRAME");
    addRow("Frame", frameRow);
    for (const char *k : {"Time", "Type", "Picture", "PTS", "Duration", "Packet"}) addRow(k);
    addSection("PIXEL");
    addRow("Position");
    addRow("Value");
    addSection("VIEW");
    addRow("Zoom", zoom_);
    addSection("SUBTITLES");
    addRow("Track", subtitles_);
    for (const char *k : {"Delay", "Cue", "Shown on", "Text"}) addRow(k);
    addSection("CACHE");
    for (const char *k : {"Decoded", "Memory", "Undecodable", "Decoder"}) addRow(k);
    addSection("FILE");
    for (const char *k : {"Name", "Container", "Codec", "Pixels", "Color", "Size", "Rate", "Frames", "Keyframes", "Bitrate",
                          "Audio", "Audio delay", "File size"})
        addRow(k);

    auto *bodySizer = new wxBoxSizer(wxVERTICAL);
    bodySizer->Add(grid_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(16));
    scroll_->SetSizer(bodySizer);
    outer->Add(scroll_, 1, wxEXPAND);
    SetSizer(outer);
    SetMinSize(wxSize(FromDIP(kWidth), -1));

    // Moving the mouse anywhere over the sidebar counts as activity (shows the controls).
    std::function<void(wxWindow *)> watch = [&](wxWindow *w) {
        w->Bind(wxEVT_MOTION, [this](wxMouseEvent &e) {
            e.Skip();
            if (onMouseActivity) onMouseActivity();
        });
        for (wxWindow *c : w->GetChildren()) watch(c);
    };
    watch(this);
}

void InfoSidebar::addSection(const wxString &title) {
    auto *l = new wxStaticText(body_, wxID_ANY, title);
    l->SetFont(theme::font(10, true));
    l->SetForegroundColour(theme::grey(0.45)); // opaque: Windows labels ignore alpha
    if (grid_->GetItemCount() > 0) {
        grid_->AddSpacer(FromDIP(8));
        grid_->AddSpacer(FromDIP(8));
    }
    grid_->Add(l, 0, wxALIGN_LEFT | wxALIGN_BOTTOM);
    grid_->AddSpacer(0);
}

void InfoSidebar::addRow(const wxString &key, wxWindow *view) {
    auto *k = new wxStaticText(body_, wxID_ANY, key, wxDefaultPosition, wxSize(FromDIP(74), -1), wxALIGN_RIGHT | wxST_NO_AUTORESIZE);
    k->SetFont(theme::font(11));
    k->SetForegroundColour(theme::grey(0.6)); // opaque: Windows labels ignore alpha
    grid_->Add(k, 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL);
    if (view) {
        grid_->Add(view, 0, wxALIGN_LEFT | wxALIGN_CENTER_VERTICAL);
        return;
    }
    const bool text = key == "Text";
    auto *v = new wxStaticText(body_, wxID_ANY, wxString::FromUTF8("–"), wxDefaultPosition,
                               wxSize(FromDIP(kWidth - 32 - 84), text ? FromDIP(56) : -1),
                               text ? wxST_NO_AUTORESIZE : (wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_MIDDLE));
    v->SetFont(text ? theme::font(11) : theme::monoFont(11));
    v->SetForegroundColour(theme::grey(0.92)); // opaque: Windows labels ignore alpha
    v->Bind(wxEVT_RIGHT_DOWN, [this, key](wxMouseEvent &) { showMenu(key); });
    // Values can be selected and copied (⌘C); where labels cannot be selected
    // (Windows), a double click copies the whole value.
    if (!platform::makeLabelSelectable(v))
        v->Bind(wxEVT_LEFT_DCLICK, [this, key](wxMouseEvent &) {
            if (onCopied) onCopied(full_[key]);
        });
    grid_->Add(v, 1, wxEXPAND | wxALIGN_CENTER_VERTICAL);
    values_[key] = v;
    order_.push_back(key);
    full_[key] = wxString::FromUTF8("–");
}

void InfoSidebar::showMenu(const wxString &key) {
    wxMenu m;
    m.Append(1, wxString::Format("Copy %s", key));
    m.Append(2, "Copy All");
    int r = GetPopupMenuSelectionFromUser(m);
    if (!onCopied) return;
    if (r == 1) onCopied(full_[key]);
    else if (r == 2) onCopied(allText());
}

wxString InfoSidebar::allText() const {
    wxString s;
    s << "Frame: " << frameField_->GetValue() << " " << total_->GetLabel() << "\n";
    for (const wxString &k : order_) s << k << ": " << full_.at(k) << "\n";
    return s;
}

void InfoSidebar::set(const wxString &key, const wxString &value) {
    auto it = values_.find(key);
    if (it == values_.end() || full_[key] == value) return;
    full_[key] = value;
    if (key == "Text") {
        // Subtitle text: wrap over a few lines.
        wxString v = value;
        it->second->SetLabel(v);
        it->second->Wrap(FromDIP(kWidth - 32 - 84));
    } else {
        it->second->SetLabel(value);
    }
    it->second->SetToolTip(value);
}

wxString InfoSidebar::value(const wxString &key) const {
    auto it = full_.find(key);
    return it == full_.end() ? wxString() : it->second;
}

bool InfoSidebar::isEditing() const { return wxWindow::FindFocus() == frameField_; }

void InfoSidebar::setFrame(const wxString &number, const wxString &total) {
    if (!isEditing() && frameField_->GetValue() != number) frameField_->ChangeValue(number);
    wxString t = "/ " + total;
    if (total_->GetLabel() != t) total_->SetLabel(t);
}

void InfoSidebar::setZoom(bool fit, double scale) {
    static const double options[] = {1, 2, 4, 8};
    int sel = -1;
    if (fit) sel = 0;
    else
        for (int i = 0; i < 4; i++)
            if (std::fabs(options[i] - scale) < 0.001) sel = i + 1;
    zoom_->setSelected(sel);
}

void InfoSidebar::setSubtitleTracks(const std::vector<wxString> &titles, int selected) {
    subtitles_->Clear();
    subtitles_->Append(titles.empty() ? wxString("None available") : wxString("Off"));
    for (const wxString &t : titles) subtitles_->Append(t);
    subtitles_->Enable(!titles.empty());
    subtitles_->SetSelection(selected >= 0 && selected < int(titles.size()) ? selected + 1 : 0);
    // Long track names are cut to the pop-up's width: each item's tooltip has it in full.
    subtitleTips_.assign(1, wxString());
    subtitleTips_.insert(subtitleTips_.end(), titles.begin(), titles.end());
    platform::setChoiceItemTooltips(subtitles_, subtitleTips_);
}

void InfoSidebar::setTopInset(int px) {
    if (!topInset_ || topInset_->GetMinSize().y == px) return;
    topInset_->AssignSpacer(wxSize(0, px));
    Layout();
}

void InfoSidebar::focusFrameField() {
    frameField_->SetFocus();
    frameField_->SelectAll();
}

} // namespace tp
