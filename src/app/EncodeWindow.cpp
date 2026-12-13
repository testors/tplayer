#include "EncodeWindow.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dirdlg.h>
#include <wx/gauge.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <algorithm>
#include <set>

#include "App.h"
#include "Background.h"
#include "Platform.h"
#include "Settings.h"
#include "Theme.h"
#include "Util.h"
#include "AppWindows.h"
#include "WxText.h"

namespace tp {

namespace {
#if defined(__WXOSX__)
const char *kRevealTitle = "Show in Finder";
const char *kNoFfmpeg = "Install it with: brew install ffmpeg (or build TPlayer with ffmpeg bundled).";
#elif defined(__WXMSW__)
const char *kRevealTitle = "Show in Explorer";
const char *kNoFfmpeg = "Put ffmpeg.exe next to TPlayer.exe, or install ffmpeg and add it to PATH.";
#else
const char *kRevealTitle = "Show in File Manager";
const char *kNoFfmpeg = "Install the ffmpeg package (e.g. sudo apt install ffmpeg).";
#endif

wxArrayString titles(const std::vector<std::string> &v) {
    wxArrayString a;
    for (const std::string &s : v) a.Add(W(s));
    return a;
}

const std::vector<EncodeFormat> &formats() {
    static const std::vector<EncodeFormat> f = {EncodeFormat::H264, EncodeFormat::HEVC, EncodeFormat::AV1, EncodeFormat::ProRes,
                                                EncodeFormat::PNG};
    return f;
}
} // namespace

EncodeWindow::EncodeWindow(std::vector<wxString> selection)
    : wxFrame(nullptr, wxID_ANY, "Encode Videos", wxDefaultPosition, wxDefaultSize,
              wxCAPTION | wxCLOSE_BOX | wxMINIMIZE_BOX | wxSYSTEM_MENU | wxCLIP_CHILDREN),
      selection_(std::move(selection)), options_(Settings::shared().encodeOptions()) {
    SetIcons(appIcons());
    build();
    Bind(wxEVT_CLOSE_WINDOW, &EncodeWindow::onClose, this);
    Centre();
    load();
    rescan();
}

EncodeWindow::~EncodeWindow() {
    // The job thread may be calling its callbacks right now: leave them alone (they only post to
    // the UI thread, and the posted work checks alive_), stop the job and let its destructor join.
    alive_.reset();
    if (job_) {
        job_->cancel();
        job_->waitUntilStopped(3);
    }
}

void EncodeWindow::build() {
    auto *panel = new wxPanel(this);
    auto *stack = new wxBoxSizer(wxVERTICAL);

    wxString titleText = selection_.size() == 1 ? fileNameOf(selection_[0])
                                                : wxString::Format("%d items selected", int(selection_.size()));
    auto *title = new wxStaticText(panel, wxID_ANY, titleText, wxDefaultPosition, wxDefaultSize,
                                   wxST_ELLIPSIZE_MIDDLE | wxST_NO_AUTORESIZE);
    wxFont tf = title->GetFont();
    tf.SetFractionalPointSize(theme::points(15));
    tf.SetWeight(wxFONTWEIGHT_SEMIBOLD);
    title->SetFont(tf);
    wxString tip;
    for (size_t i = 0; i < selection_.size() && i < 20; i++) tip += (i ? "\n" : "") + selection_[i];
    title->SetToolTip(tip);
    found_ = new wxStaticText(panel, wxID_ANY, "");
    wxFont sf = found_->GetFont();
    sf.SetFractionalPointSize(theme::points(12));
    found_->SetFont(sf);
    found_->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
    auto *header = new wxBoxSizer(wxVERTICAL);
    header->Add(title, 0, wxEXPAND);
    header->AddSpacer(2);
    header->Add(found_, 0, wxEXPAND);
    stack->Add(header, 0, wxEXPAND);
    stack->AddSpacer(14);

    const wxSize popupSize(FromDIP(230), -1);
    format_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, popupSize, titles(EncodeOptions::formatTitles()));
    encoder_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, popupSize, titles(EncodeOptions::encoderTitles()));
    quality_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, popupSize, titles(EncodeOptions::qualityTitles()));
    keyframes_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, popupSize, titles(EncodeOptions::keyframeTitles()));
    wxArrayString res;
    for (int r : EncodeOptions::resolutions()) res.Add(W(EncodeOptions::resolutionTitle(r)));
    resolution_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, wxSize(FromDIP(110), -1), res);
    audio_ = new wxChoice(panel, wxID_ANY, wxDefaultPosition, popupSize, titles(EncodeOptions::audioTitles()));
    noUpscale_ = new wxCheckBox(panel, wxID_ANY, "Don't upscale smaller videos");
    subfolders_ = new wxCheckBox(panel, wxID_ANY, "Include subfolders");
    keyframes_->SetToolTip("All-intra makes every frame a keyframe: instant stepping in any player, larger files.");
    encoder_->SetToolTip(W(EncodeOptions::hardwareDescription()));
    for (wxChoice *c : {format_, encoder_, quality_, keyframes_, resolution_, audio_})
        c->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) { optionsChanged(); });
    for (wxCheckBox *c : {noUpscale_, subfolders_}) c->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent &) { optionsChanged(); });
    hint_ = new wxStaticText(panel, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(330), -1));
    wxFont hf = hint_->GetFont();
    hf.SetFractionalPointSize(theme::points(11));
    hint_->SetFont(hf);
    hint_->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));

    auto *grid = new wxFlexGridSizer(2, FromDIP(9), FromDIP(10));
    auto label = [panel](const char *s) { return new wxStaticText(panel, wxID_ANY, s); };
    auto row = [&](const char *l, wxWindow *w) {
        grid->Add(label(l), 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL);
        grid->Add(w, 0, wxALIGN_CENTER_VERTICAL);
    };
    row("Format:", format_);
    grid->AddSpacer(0);
    grid->Add(hint_, 0, wxBOTTOM, FromDIP(4));
    row("Encoder:", encoder_);
    row("Quality:", quality_);
    row("Keyframes:", keyframes_);
    auto *resRow = new wxBoxSizer(wxHORIZONTAL);
    resRow->Add(resolution_, 0, wxALIGN_CENTER_VERTICAL);
    resRow->AddSpacer(FromDIP(10));
    resRow->Add(noUpscale_, 0, wxALIGN_CENTER_VERTICAL);
    grid->Add(label("Resolution:"), 0, wxALIGN_RIGHT | wxALIGN_CENTER_VERTICAL);
    grid->Add(resRow, 0, wxALIGN_CENTER_VERTICAL);
    row("Audio:", audio_);
    grid->AddSpacer(0);
    grid->Add(subfolders_, 0);
    stack->Add(grid, 0);
    stack->AddSpacer(14);

    progress_ = new wxGauge(panel, wxID_ANY, 1000, wxDefaultPosition, wxSize(-1, FromDIP(8)));
    stack->Add(progress_, 0, wxEXPAND);
    stack->AddSpacer(6);
    status_ = new wxStaticText(panel, wxID_ANY, " ", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_MIDDLE | wxST_NO_AUTORESIZE);
    status_->SetFont(theme::monoFont(11));
    status_->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
    stack->Add(status_, 0, wxEXPAND);
    stack->AddSpacer(14);

    errorsButton_ = new wxButton(panel, wxID_ANY, "Show Errors");
    reveal_ = new wxButton(panel, wxID_ANY, kRevealTitle);
    stop_ = new wxButton(panel, wxID_ANY, "Stop");
    start_ = new wxButton(panel, wxID_ANY, utf8("Choose Output Folder && Start…"));
    start_->SetDefault();
    errorsButton_->Hide();
    reveal_->Hide();
    stop_->Disable();
    start_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { startTapped(); });
    stop_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { stopTapped(); });
    reveal_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        if (!lastOutput_.empty()) platform::revealInFileManager({lastOutput_});
    });
    errorsButton_->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
        wxString text;
        for (size_t i = 0; i < lastErrors_.size() && i < 30; i++) text += (i ? "\n\n" : "") + W(lastErrors_[i]);
        if (lastErrors_.size() > 30) text += utf8("\n\n…");
        wxMessageDialog d(this, text, lastErrors_.size() == 1 ? wxString("1 problem") : wxString::Format("%d problems", int(lastErrors_.size())),
                          wxOK | wxICON_WARNING);
        d.ShowModal();
    });
    auto *buttons = new wxBoxSizer(wxHORIZONTAL);
    buttons->Add(errorsButton_, 0, wxRIGHT, FromDIP(8));
    buttons->Add(reveal_, 0);
    buttons->AddStretchSpacer(1);
    buttons->Add(stop_, 0, wxRIGHT, FromDIP(8));
    buttons->Add(start_, 0);
    stack->Add(buttons, 0, wxEXPAND);

    auto *outer = new wxBoxSizer(wxVERTICAL);
    outer->Add(stack, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(22));
    outer->InsertSpacer(0, FromDIP(18));
    outer->AddSpacer(FromDIP(18));
    outer->SetMinSize(FromDIP(wxSize(520, -1)));
    panel->SetSizer(outer);
    auto *top = new wxBoxSizer(wxVERTICAL);
    top->Add(panel, 1, wxEXPAND);
    SetSizerAndFit(top);
}

// MARK: Options

void EncodeWindow::load() {
    auto fi = std::find(formats().begin(), formats().end(), options_.format);
    format_->SetSelection(int(fi - formats().begin()));
    encoder_->SetSelection(int(options_.encoder));
    quality_->SetSelection(int(options_.quality));
    keyframes_->SetSelection(int(options_.keyframes));
    const auto &rs = EncodeOptions::resolutions();
    auto ri = std::find(rs.begin(), rs.end(), options_.resolution);
    resolution_->SetSelection(ri == rs.end() ? 0 : int(ri - rs.begin()));
    audio_->SetSelection(int(options_.audio));
    noUpscale_->SetValue(options_.noUpscale);
    subfolders_->SetValue(options_.includeSubfolders);
    updateControls();
}

void EncodeWindow::optionsChanged() {
    bool oldSub = options_.includeSubfolders;
    options_.format = formats()[size_t(std::max(0, format_->GetSelection()))];
    options_.encoder = EncodeOptions::Encoder(std::max(0, encoder_->GetSelection()));
    options_.quality = EncodeOptions::Quality(std::max(0, quality_->GetSelection()));
    options_.keyframes = EncodeOptions::Keyframes(std::max(0, keyframes_->GetSelection()));
    options_.resolution = EncodeOptions::resolutions()[size_t(std::max(0, resolution_->GetSelection()))];
    options_.audio = EncodeOptions::Audio(std::max(0, audio_->GetSelection()));
    options_.noUpscale = noUpscale_->GetValue();
    options_.includeSubfolders = subfolders_->GetValue();
    Settings::shared().setEncodeOptions(options_);
    updateControls();
    if (oldSub != options_.includeSubfolders) rescan();
}

void EncodeWindow::updateControls() {
    const bool running = job_ != nullptr;
    const EncodeFormat f = options_.format;
    format_->Enable(!running);
    encoder_->Enable(!running && EncodeOptions::hasEncoderChoice(f));
    quality_->Enable(!running && EncodeOptions::hasQuality(f));
    keyframes_->Enable(!running && EncodeOptions::hasKeyframes(f));
    resolution_->Enable(!running);
    noUpscale_->Enable(!running && options_.resolution != 0);
    audio_->Enable(!running && EncodeOptions::hasAudio(f));
    bool anyFolder = std::any_of(selection_.begin(), selection_.end(), [](const wxString &s) { return isDirectory(U(s)); });
    subfolders_->Enable(!running && anyFolder);
    wxString hint = W(EncodeOptions::formatHint(f));
    if (hint_->GetLabel() != hint) {
        hint_->SetLabel(hint);
        hint_->Wrap(FromDIP(330));
        GetSizer()->Fit(this);
        Layout();
    }
    start_->Enable(!running && inputCount_ > 0);
    stop_->Enable(running);
}

/// Counts the videos the selection expands to.
void EncodeWindow::rescan() {
    int gen = ++scanGeneration_;
    std::vector<std::string> sel = U(selection_);
    bool rec = options_.includeSubfolders;
    found_->SetLabel(utf8("Looking for videos…"));
    std::weak_ptr<int> alive = alive_;
    runInBackground([this, gen, sel, rec, alive] {
        std::vector<std::string> errs;
        int n = int(BatchEncoder::inputs(sel, std::string(), rec, errs).size());
        postToUI([this, gen, n, errs, alive] {
            if (!alive.lock() || gen != scanGeneration_) return;
            inputCount_ = n;
            scanErrors_ = errs;
            wxString s = n == 0 ? wxString("No videos found") : (n == 1 ? wxString("1 video") : wxString::Format("%d videos", n));
            if (!errs.empty())
                s += wxString::Format(utf8(" · %d item%s skipped"), int(errs.size()), errs.size() == 1 ? "" : "s");
            found_->SetLabel(s);
            updateControls();
        });
    });
}

// MARK: Run

void EncodeWindow::startTapped() {
    if (job_) return;
    std::string ffmpeg = BatchEncoder::ffmpegPath();
    if (ffmpeg.empty()) {
        wxMessageDialog d(this, kNoFfmpeg, "ffmpeg not found", wxOK | wxICON_WARNING);
        d.ShowModal();
        return;
    }
    wxString dir = lastOutput_;
    if (dir.empty() && !selection_.empty()) dir = W(parentDirectory(U(selection_.front())));
    wxDirDialog d(this, "Choose where to save the encoded videos (existing files are never replaced).", dir,
                  wxDD_DEFAULT_STYLE | wxDD_NEW_DIR_BUTTON);
    if (d.ShowModal() != wxID_OK) return;
    run(d.GetPath(), ffmpeg);
}

void EncodeWindow::startInto(const wxString &output) {
    std::string ffmpeg = BatchEncoder::ffmpegPath();
    if (!job_ && !ffmpeg.empty() && inputCount_ > 0) run(output, ffmpeg);
}

void EncodeWindow::run(const wxString &output, const std::string &ffmpeg) {
    lastOutput_ = output;
    lastErrors_.clear();
    reveal_->Hide();
    errorsButton_->Hide();
    progress_->SetValue(0);
    status_->SetLabel(utf8("Starting…"));
    job_ = std::make_unique<BatchEncodeJob>(U(selection_), U(output), options_, ffmpeg, Settings::shared().frameNumberBase());
    BatchEncodeJob *j = job_.get();
    std::weak_ptr<int> alive = alive_;
    j->onProgress = [this, j, alive](const BatchEncodeJob::Progress &p) {
        postToUI([this, j, alive, p] {
            if (!alive.lock() || job_.get() != j) return;
            double frac = p.fraction >= 0 ? p.fraction : 0;
            progress_->SetValue(int(std::lround(1000 * (p.index + frac) / std::max(p.count, 1))));
            wxString s = wxString::Format("%d / %d   %s", p.index + 1, p.count, W(p.name));
            if (p.fraction >= 0) s += wxString::Format("   %d%%", int(p.fraction * 100));
            if (!p.speed.empty()) s += "   " + W(p.speed);
            status_->SetLabel(s);
        });
    };
    j->onFinish = [this, alive](const EncodeReport &r) {
        postToUI([this, alive, r] {
            if (alive.lock()) finished(r);
        });
    };
    updateControls();
    Layout();
    j->start();
}

void EncodeWindow::finished(const EncodeReport &r) {
    if (job_) {
        job_->waitUntilStopped(1);
        job_.reset();
    }
    lastErrors_ = r.errors;
    if (!r.cancelled) progress_->SetValue(1000);
    wxString s = r.cancelled ? "Stopped. " : "Done. ";
    s += r.written == 1 ? wxString("1 file encoded") : wxString::Format("%d files encoded", r.written);
    if (!r.errors.empty()) s += wxString::Format(", %d problem%s", int(r.errors.size()), r.errors.size() == 1 ? "" : "s");
    status_->SetLabel(s);
    reveal_->Show(r.written > 0);
    errorsButton_->Show(!r.errors.empty());
    updateControls();
    Layout();
    if (!IsActive()) RequestUserAttention(wxUSER_ATTENTION_INFO);
    if (closeWhenStopped_) Close(true);
}

void EncodeWindow::stopTapped() {
    if (!job_) return;
    status_->SetLabel(utf8("Stopping…"));
    stop_->Disable();
    job_->cancel();
}

void EncodeWindow::stopAndWait() {
    if (!job_) return;
    job_->cancel();
    job_->waitUntilStopped(3);
}

void EncodeWindow::onClose(wxCloseEvent &e) {
    if (job_ && e.CanVeto()) {
        wxMessageDialog d(this, "The file being encoded now is discarded. Files already finished are kept.", "Stop encoding?",
                          wxYES_NO | wxICON_QUESTION);
        d.SetYesNoLabels("Stop", "Continue");
        if (d.ShowModal() == wxID_YES) {
            closeWhenStopped_ = true;
            stopTapped();
        }
        e.Veto();
        return;
    }
    App::get().encoderClosed(this);
    Destroy();
}

} // namespace tp
