#pragma once
// "Encode Videos" window: opened from the Finder (Services ▸ Encode with TPlayer), the Explorer context
// menu, File ▸ Encode Videos… or File ▸ Encode This Video…. Pick options, choose the output folder,
// watch progress, open the results.

#include <wx/frame.h>

#include <memory>
#include <vector>

#include "BatchEncoder.h"

class wxButton;
class wxCheckBox;
class wxChoice;
class wxGauge;
class wxStaticText;

namespace tp {

class EncodeWindow : public wxFrame {
public:
    explicit EncodeWindow(std::vector<wxString> selection);
    ~EncodeWindow() override;

    bool isRunning() const { return job_ != nullptr; }
    /// Stops a running job (e.g. when quitting) and waits briefly so partial files are cleaned up.
    void stopAndWait();
    /// Starts encoding into `output` without the folder dialog (tests).
    void startInto(const wxString &output);

private:
    void build();
    void load();
    void optionsChanged();
    void updateControls();
    void rescan();
    void startTapped();
    void run(const wxString &output, const std::string &ffmpeg);
    void finished(const EncodeReport &r);
    void stopTapped();
    void onClose(wxCloseEvent &e);

    std::vector<wxString> selection_;
    EncodeOptions options_;
    wxChoice *format_ = nullptr, *encoder_ = nullptr, *quality_ = nullptr, *keyframes_ = nullptr, *resolution_ = nullptr,
             *audio_ = nullptr;
    wxCheckBox *noUpscale_ = nullptr, *subfolders_ = nullptr;
    wxStaticText *found_ = nullptr, *hint_ = nullptr, *status_ = nullptr;
    wxGauge *progress_ = nullptr;
    wxButton *start_ = nullptr, *stop_ = nullptr, *reveal_ = nullptr, *errorsButton_ = nullptr;

    std::unique_ptr<BatchEncodeJob> job_;
    int inputCount_ = 0;
    std::vector<std::string> scanErrors_;
    wxString lastOutput_;
    std::vector<std::string> lastErrors_;
    bool closeWhenStopped_ = false;
    int scanGeneration_ = 0;
    std::shared_ptr<int> alive_ = std::make_shared<int>(1);
};

} // namespace tp
