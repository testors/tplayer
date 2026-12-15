#pragma once
// Displays one decoded frame: fit / exact pixel zoom (nearest neighbour when magnified), panning,
// the subtitle overlay, the HUD overlays and mapping of window points to video pixels.
//
// OpenGL draws Y'CbCr pictures directly (the stream's matrix and range only, no colour management,
// so pixel values stay predictable for analysis). Where OpenGL is not usable (remote desktop
// sessions, broken drivers, TPLAYER_SOFTWARE=1) the same picture is composed with swscale and drawn
// as a bitmap.

#include <wx/gdicmn.h>
#include <wx/geometry.h>
#include <wx/image.h>
#include <wx/timer.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "Frame.h"
#include "Overlays.h"
#include "Subtitles.h"

class wxWindow;
class wxMouseEvent;
class wxDC;

namespace tp {

class VideoCanvas {
public:
    explicit VideoCanvas(wxWindow *parent);
    ~VideoCanvas();
    VideoCanvas(const VideoCanvas &) = delete;
    VideoCanvas &operator=(const VideoCanvas &) = delete;

    /// The widget to put in a layout (OpenGL canvas or plain window).
    wxWindow *widget() const { return widget_; }
    bool usesOpenGL() const { return gl_ != nullptr && !glFailed_; }
    /// "OpenGL 4.1 (Apple M1)" / "software"
    wxString rendererDescription() const;

    // Picture
    void setFrame(FramePtr f);
    const FramePtr &frame() const { return frame_; }
    void setDimmed(bool d);
    void setSampleAspect(double a);
    wxSize videoSize() const { return videoSize_; }

    // Zoom
    bool isFit() const { return fit_; }
    /// Physical pixels per video pixel at the current zoom.
    double effectiveScale() const;
    void setZoomFit();
    /// anchor: canvas point (DIP) that keeps showing the same video point (default: the centre).
    void setZoomScale(double s, std::optional<wxPoint2DDouble> anchor = std::nullopt);
    void zoomIn(std::optional<wxPoint2DDouble> anchor = std::nullopt);
    void zoomOut(std::optional<wxPoint2DDouble> anchor = std::nullopt);

    // Subtitles
    /// Physical size of the canvas subtitles are rendered on (the picture's "fit" rectangle).
    wxSize subtitleCanvasSize() const;
    void setSubtitle(const SubtitleTrack::Rendered &r);
    void clearSubtitle();

    // Overlays (drawn in this order, above the picture)
    void setOverlays(std::vector<Overlay *> o) { overlays_ = std::move(o); }
    /// Call after changing an overlay (content, rectangle or opacity animation).
    void overlaysChanged();

    /// Canvas size in DIP and physical pixels per DIP.
    SizeD sizeDIP() const;
    double dipScale() const;
    /// Video pixel under a canvas point (DIP).
    std::optional<wxPoint> videoPixel(double x, double y) const;
    std::optional<wxPoint2DDouble> lastPointer() const { return lastPointer_; }

    void refresh();
    /// What is on screen (picture, subtitles and overlays) at physical resolution.
    wxImage capture();

    // Callbacks (UI thread)
    /// Mouse events go here first (overlay interaction); return true when consumed. Point in DIP.
    std::function<bool(wxMouseEvent &, double, double)> overlayMouse;
    std::function<void()> onMouseActivity;
    std::function<void()> onMouseLeft;
    /// The system took the mouse away during a press (no button-up follows).
    std::function<void()> onCaptureLost;
    std::function<void(std::optional<wxPoint>)> onPointer;
    std::function<void()> onZoomChanged;
    std::function<void()> onCanvasChanged;
    std::function<void()> onSingleClick;
    std::function<void()> onDoubleClick;
    std::function<void(int)> onScrollStep;
    std::function<void()> onResize;
    /// Each step of an overlay animation (after the opacities changed).
    std::function<void()> onAnimationStep;

    // Implementation (called by the widgets)
    void paintGL();
    void paintSoftware(wxDC &dc);
    void handleMouse(wxMouseEvent &e);
    void handleSize();

private:
    struct GL;
    wxSize physicalSize() const;
    wxRect2DDouble imageRect() const; // physical pixels, origin top-left
    wxRect2DDouble fitRect() const;
    void clampPan();
    void reportPointer();
    bool canPan() const;
    bool animate();
    bool initGL();
    void drawGL(bool present);
    std::vector<uint8_t> composeSoftware(int w, int h);

    wxWindow *widget_ = nullptr;
    std::unique_ptr<GL> gl_;
    bool glFailed_ = false;

    FramePtr frame_;
    bool frameDirty_ = true;
    bool dimmed_ = false;
    double sampleAspect_ = 1;
    wxSize videoSize_;
    bool fit_ = true;
    double scale_ = 1;
    wxPoint2DDouble pan_; // physical pixels, image centre offset from the view centre (y down)

    SubtitleTrack::Rendered sub_;
    bool subVisible_ = false;
    bool subDirty_ = false;

    std::vector<Overlay *> overlays_;
    wxTimer animTimer_;

    std::optional<wxPoint2DDouble> lastPointer_;
    wxPoint2DDouble pressPos_;
    bool pressed_ = false, didDrag_ = false, overlayDrag_ = false, swallowUp_ = false;
    double scrollAccum_ = 0;
};

} // namespace tp
