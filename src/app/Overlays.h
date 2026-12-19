#pragma once
// IINA-style overlays drawn over the video: the floating controller (OSC) with its seek bar, the OSD
// in the top-left corner, HUD boxes (decoding / loading), the seek bar tooltip and the "go to frame"
// panel. Each overlay paints itself with wxGraphicsContext into premultiplied RGBA pixels that the
// video canvas composites (OpenGL textures or the software renderer) with an animated opacity.
// Geometry is in DIP (device independent pixels), origin top-left of the canvas.


#include <wx/string.h>

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

class wxGraphicsContext;

namespace tp {

struct SizeD {
    double x = 0, y = 0;
};

struct RectD {
    double x = 0, y = 0, w = 0, h = 0;
    bool contains(double px, double py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    double right() const { return x + w; }
    double bottom() const { return y + h; }
};

/// One overlay: its rectangle, opacity animation and rendered pixels.
class Overlay {
public:
    virtual ~Overlay() = default;

    RectD rect;
    /// Rendered pixels (premultiplied RGBA, rows top to bottom) at `scale` physical pixels per DIP.
    std::vector<uint8_t> pixels;
    int pixelWidth = 0, pixelHeight = 0;
    /// Bumped whenever the pixels change (texture upload).
    uint64_t version = 0;

    double opacity() const { return opacity_; }
    bool isVisible() const { return opacity_ > 0.001 || target_ > 0; }
    /// Fades to `target` over `seconds` (0: at once).
    void fadeTo(double target, double seconds);
    void setOpacity(double o);
    /// Advances the animation; true while it is still running.
    bool animate(double now);
    bool isAnimating() const { return animating_; }

    void setNeedsRender() { dirty_ = true; }
    /// Repaints the pixels if needed (size or content changed). True if they changed.
    bool render(double scale);

protected:
    virtual void paint(wxGraphicsContext *gc, double w, double h) = 0;

private:
    bool dirty_ = true;
    double renderedScale_ = 0;
    double renderedW_ = 0, renderedH_ = 0;
    double opacity_ = 0, from_ = 0, target_ = 0;
    double animStart_ = 0, animDuration_ = 0;
    bool animating_ = false;
};

/// Fonts shared by the overlays.
enum class FontKind { Mono, UI };
/// Text width / height for overlay layout (DIP).
SizeD measureText(const wxString &s, double px, FontKind kind, bool bold = false);

// MARK: Controller

class OscOverlay : public Overlay {
public:
    static constexpr double kWidth = 500, kHeight = 74;

    enum class Part {
        None, Background, PrevKey, Prev, Play, Next, NextKey, Sidebar, FullScreen, Mute, Volume, Speed,
        LeftLabel, RightLabel, SeekBar
    };

    // State
    bool playing = false, fullScreen = false, sidebarVisible = false;
    double speed = 1;
    double volume = 1;
    bool muted = false, audioAvailable = false;
    wxString leftLabel, rightLabel;
    int frameCount = 0, position = 0;
    /// While the file is still being indexed: the share (0...1) of the seek bar that the `frameCount`
    /// frames indexed so far take. The bar stands for the whole file, and the rest of it is not
    /// reachable yet. -1 once indexed.
    double indexedShare = -1;
    std::vector<std::pair<int, int>> cachedRanges;
    std::vector<int> keyframes;

    /// Interaction state (drawn: hover / pressed highlights, seek hover line).
    Part hover = Part::None, pressed = Part::None;
    int seekHover = -1;

    Part hitTest(double x, double y) const; // canvas DIP
    bool isPartVisible(Part p) const;
    RectD partRect(Part p) const; // canvas DIP
    /// Seek bar track in canvas DIP.
    RectD seekTrack() const;
    /// `frameCount` for a place in the part of the bar that is not indexed yet.
    int frameAtX(double x) const;
    double xForFrame(int frame) const;
    double volumeAt(double x) const;
    wxString tooltip(Part p) const;

protected:
    void paint(wxGraphicsContext *gc, double w, double h) override;

private:
    static constexpr double kMinSpeedWidth = 54;
    RectD localRect(Part p) const;
    /// Share of the seek track the frames take: all of it, unless the file is still being indexed.
    double seekShare() const { return indexedShare >= 0 ? std::min(indexedShare, 1.0) : 1; }
    /// Right edge of the speed button, and the room between it and the transport buttons (local DIP).
    double speedRight() const;
    double speedRoom() const;
};

// MARK: OSD

class OsdOverlay : public Overlay {
public:
    wxString text, sub;
    double progress = -1;
    /// Sets the text and computes the size (max width: canvas width - 24).
    void set(const wxString &text, const wxString &sub, double progress, double maxWidth);

protected:
    void paint(wxGraphicsContext *gc, double w, double h) override;
};

// MARK: HUD boxes

/// A centred box with a line of text and an optional spinner or progress bar.
class InfoBoxOverlay : public Overlay {
public:
    wxString text;
    bool busy = false;
    double progress = -1;
    int spin = 0;
    void layout(double canvasW, double canvasH);

protected:
    void paint(wxGraphicsContext *gc, double w, double h) override;
};

class SeekTipOverlay : public Overlay {
public:
    wxString text;
    /// Above the controller, centred on x (canvas DIP).
    void place(double x, double oscTop, double canvasW);

protected:
    void paint(wxGraphicsContext *gc, double w, double h) override;
};

/// "Go to frame" panel with its own text field (drawn: native fields cannot float over video).
class JumpOverlay : public Overlay {
public:
    wxString text;
    int caret = 0;          // insertion point, in characters
    int anchor = 0;         // the other end of the selection (== caret: no selection)
    bool caretOn = true;    // blink phase
    bool focused = true;    // keys go to the field (a click on the video takes them away)
    void place(double canvasW, double top);

    // Editing, as in a text field.
    void clear();
    bool hasSelection() const { return anchor != caret; }
    int selectionStart() const { return std::min(anchor, caret); }
    int selectionEnd() const { return std::max(anchor, caret); }
    wxString selectedText() const { return text.Mid(size_t(selectionStart()), size_t(selectionEnd() - selectionStart())); }
    void selectAll();
    void insert(const wxString &s); // replaces the selection
    void deleteBackward(bool word);
    void deleteForward();
    void moveTo(int i, bool extend);
    /// Start of the word before / after the caret.
    int wordLeft() const;
    int wordRight() const;
    /// The field, in overlay coordinates, and the character boundary nearest to a point in it.
    RectD fieldRect() const;
    int indexAt(double localX) const;

protected:
    void paint(wxGraphicsContext *gc, double w, double h) override;

private:
    mutable int firstVisible_ = 0; // long text scrolls to keep the caret in view
};

/// Darkens the strip under a title bar that floats over the video (macOS).
class ShadeOverlay : public Overlay {
protected:
    void paint(wxGraphicsContext *gc, double w, double h) override;
};

} // namespace tp
