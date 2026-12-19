#include "Overlays.h"

#include <wx/brush.h>
#include <wx/graphics.h>
#include <wx/pen.h>
#include <wx/image.h>
#include <wx/settings.h>

#include <algorithm>
#include <cmath>
#include <memory>

#include "Settings.h"

namespace tp {

namespace {

const wxColour kWhite(255, 255, 255);
const wxColour kAccent(10, 132, 255);
const wxColour kYellow(255, 214, 10);

wxColour white(double a) { return wxColour(255, 255, 255, (unsigned char)std::lround(std::clamp(a, 0.0, 1.0) * 255)); }

wxString monoFace() {
#if defined(__WXOSX__)
    return "Menlo";
#elif defined(__WXMSW__)
    return "Consolas";
#else
    return "DejaVu Sans Mono";
#endif
}

wxString uiFace() {
    static wxString face = [] {
        wxString f = wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT).GetFaceName();
#if defined(__WXOSX__)
        if (f.empty() || f.StartsWith(".")) f = "Helvetica Neue";
#endif
        return f;
    }();
    return face;
}

wxGraphicsFont makeFont(wxGraphicsContext *gc, double px, FontKind kind, bool bold, const wxColour &c) {
    return gc->CreateFont(px, kind == FontKind::Mono ? monoFace() : uiFace(), bold ? wxFONTFLAG_BOLD : wxFONTFLAG_DEFAULT, c);
}

wxGraphicsContext *measuringContext() {
    // Never deleted: static objects are destroyed after wxWidgets has shut its renderer down (Direct2D / GDI+
    // on Windows), and deleting a context then crashes TPlayer as it exits. The process's end frees it.
    static wxGraphicsContext *gc = wxGraphicsRenderer::GetDefaultRenderer()->CreateMeasuringContext();
    return gc;
}

double textWidth(wxGraphicsContext *gc, const wxString &s) {
    double w = 0, h = 0;
    gc->GetTextExtent(s, &w, &h);
    return w;
}

/// Text shortened with an ellipsis to fit `maxW` (end or middle).
wxString elide(wxGraphicsContext *gc, const wxString &s, double maxW, bool middle = false) {
    if (textWidth(gc, s) <= maxW || s.empty()) return s;
    const wxString dots = wxString::FromUTF8("…");
    if (middle) {
        size_t keep = s.length();
        while (keep > 1) {
            keep--;
            size_t head = (keep + 1) / 2, tail = keep - head;
            wxString t = s.Left(head) + dots + s.Right(tail);
            if (textWidth(gc, t) <= maxW) return t;
        }
        return dots;
    }
    wxString t = s;
    while (!t.empty()) {
        t.RemoveLast();
        if (textWidth(gc, t + dots) <= maxW) return t + dots;
    }
    return dots;
}

void hudPanel(wxGraphicsContext *gc, double w, double h, double radius, double alpha) {
    gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(255, 255, 255, 28)).Width(1)));
    gc->SetBrush(wxBrush(wxColour(24, 24, 26, (unsigned char)std::lround(alpha * 255))));
    gc->DrawRoundedRectangle(0.5, 0.5, w - 1, h - 1, radius);
}

void fillRounded(wxGraphicsContext *gc, double x, double y, double w, double h, double r, const wxColour &c) {
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(c));
    if (w <= 0 || h <= 0) return;
    gc->DrawRoundedRectangle(x, y, w, h, std::min(r, std::min(w, h) / 2));
}

void fillRect(wxGraphicsContext *gc, double x, double y, double w, double h, const wxColour &c) {
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(c));
    gc->DrawRectangle(x, y, w, h);
}

wxString speedText(double rate) {
    wxString s = wxString::Format("%g", std::fabs(rate)) + wxString::FromUTF8("×");
    if (rate < 0) s += wxString::FromUTF8(" ◀");
    return s;
}

} // namespace

SizeD measureText(const wxString &s, double px, FontKind kind, bool bold) {
    wxGraphicsContext *gc = measuringContext();
    gc->SetFont(makeFont(gc, px, kind, bold, kWhite));
    double w = 0, h = 0;
    gc->GetTextExtent(s.empty() ? wxString("Ag") : s, &w, &h);
    if (s.empty()) w = 0;
    return {w, h};
}

// MARK: Overlay

void Overlay::fadeTo(double target, double seconds) {
    if (seconds <= 0) {
        setOpacity(target);
        return;
    }
    if (target == target_ && (animating_ || opacity_ == target)) return;
    from_ = opacity_;
    target_ = target;
    animStart_ = -1; // starts at the next animate()
    animDuration_ = seconds;
    animating_ = true;
}

void Overlay::setOpacity(double o) {
    opacity_ = target_ = from_ = o;
    animating_ = false;
}

bool Overlay::animate(double now) {
    if (!animating_) return false;
    if (animStart_ < 0) animStart_ = now;
    double t = animDuration_ > 0 ? std::clamp((now - animStart_) / animDuration_, 0.0, 1.0) : 1;
    double e = 1 - std::pow(1 - t, 3); // ease out
    opacity_ = from_ + (target_ - from_) * e;
    if (t >= 1) {
        opacity_ = target_;
        animating_ = false;
    }
    return animating_;
}

bool Overlay::render(double scale) {
    if (rect.w < 1 || rect.h < 1) {
        // Nothing to show (e.g. the title bar shade in full screen): drop the old pixels.
        if (!pixels.empty()) {
            pixels.clear();
            pixelWidth = pixelHeight = 0;
            renderedW_ = renderedH_ = 0;
            version++;
        }
        return false;
    }
    if (!dirty_ && scale == renderedScale_ && rect.w == renderedW_ && rect.h == renderedH_) return false;
    dirty_ = false;
    renderedScale_ = scale;
    renderedW_ = rect.w;
    renderedH_ = rect.h;
    int pw = std::max(1, int(std::ceil(rect.w * scale))), ph = std::max(1, int(std::ceil(rect.h * scale)));
    wxImage img(pw, ph, true);
    img.InitAlpha();
    std::fill(img.GetAlpha(), img.GetAlpha() + size_t(pw) * size_t(ph), 0);
    {
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(img));
        if (!gc) return false;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        gc->SetInterpolationQuality(wxINTERPOLATION_GOOD);
        gc->Scale(scale, scale);
        paint(gc.get(), rect.w, rect.h);
    }
    pixelWidth = pw;
    pixelHeight = ph;
    pixels.resize(size_t(pw) * size_t(ph) * 4);
    const unsigned char *rgb = img.GetData(), *a = img.GetAlpha();
    uint8_t *d = pixels.data();
    for (size_t i = 0, n = size_t(pw) * size_t(ph); i < n; i++, rgb += 3, d += 4) {
        unsigned al = a ? a[i] : 255;
        d[0] = uint8_t((rgb[0] * al + 127) / 255);
        d[1] = uint8_t((rgb[1] * al + 127) / 255);
        d[2] = uint8_t((rgb[2] * al + 127) / 255);
        d[3] = uint8_t(al);
    }
    version++;
    return true;
}

// MARK: Controller

namespace {
/// Icon buttons: glyph size, the button is glyph + 8 square.
double glyphSize(OscOverlay::Part p) {
    using P = OscOverlay::Part;
    switch (p) {
    case P::PrevKey: case P::NextKey: return 13;
    case P::Prev: case P::Next: return 17;
    case P::Play: return 24;
    case P::Sidebar: return 15;
    case P::FullScreen: return 13;
    case P::Mute: return 14;
    default: return 0;
    }
}
} // namespace

bool OscOverlay::isPartVisible(Part p) const {
    double w = rect.w;
    switch (p) {
    case Part::Volume: return w >= 470;
    case Part::Speed: return w >= 420 && speedRoom() >= kMinSpeedWidth;
    case Part::PrevKey: case Part::NextKey: return w >= 380;
    case Part::Sidebar: return w >= 340;
    case Part::None: return false;
    default: return true;
    }
}

RectD OscOverlay::localRect(Part p) const {
    const double w = rect.w, h = rect.h, top = 8, rowH = 32;
    auto button = [&](Part b, double x) {
        double s = glyphSize(b) + 8;
        return RectD{x, top + (rowH - s) / 2, s, s};
    };
    switch (p) {
    case Part::PrevKey: case Part::Prev: case Part::Play: case Part::Next: case Part::NextKey: {
        const Part order[] = {Part::PrevKey, Part::Prev, Part::Play, Part::Next, Part::NextKey};
        double spacing = w < 380 ? 14 : 20, total = 0;
        int n = 0;
        for (Part b : order)
            if (isPartVisible(b)) {
                total += glyphSize(b) + 8;
                n++;
            }
        total += spacing * (n - 1);
        double x = std::floor((w - total) / 2);
        for (Part b : order) {
            if (!isPartVisible(b)) continue;
            if (b == p) return button(b, x);
            x += glyphSize(b) + 8 + spacing;
        }
        return {};
    }
    case Part::Mute: return button(Part::Mute, 12);
    case Part::Volume: {
        RectD m = button(Part::Mute, 12);
        return {m.right() + 4, top + (rowH - 16) / 2, 64, 16};
    }
    case Part::FullScreen: return button(Part::FullScreen, w - 14 - (glyphSize(Part::FullScreen) + 8));
    case Part::Sidebar: {
        RectD f = localRect(Part::FullScreen);
        return button(Part::Sidebar, f.x - 10 - (glyphSize(Part::Sidebar) + 8));
    }
    case Part::Speed: {
        // Grows with its text ("0.0625× ◀"), never over the transport buttons (isPartVisible hides it
        // when even the narrowest button does not fit).
        double sw = std::max(kMinSpeedWidth, std::ceil(measureText(speedText(speed), 12, FontKind::Mono, true).x) + 12);
        sw = std::min(sw, speedRoom());
        return {speedRight() - sw, top + (rowH - 24) / 2, sw, 24};
    }
    case Part::LeftLabel: case Part::RightLabel: case Part::SeekBar: {
        double lw = w < 400 ? 80 : 92, by = h - 6 - 22;
        if (p == Part::LeftLabel) return {10, by, lw, 22};
        if (p == Part::RightLabel) return {w - 10 - lw, by, lw, 22};
        return {10 + lw + 6, by, w - 2 * (10 + lw + 6), 22};
    }
    case Part::Background: return {0, 0, w, h};
    case Part::None: return {};
    }
    return {};
}

double OscOverlay::speedRight() const {
    return isPartVisible(Part::Sidebar) ? localRect(Part::Sidebar).x - 6 : localRect(Part::FullScreen).x - 10;
}

double OscOverlay::speedRoom() const {
    RectD last = localRect(isPartVisible(Part::NextKey) ? Part::NextKey : Part::Next);
    return speedRight() - last.right() - 6;
}

RectD OscOverlay::partRect(Part p) const {
    RectD r = localRect(p);
    r.x += rect.x;
    r.y += rect.y;
    return r;
}

OscOverlay::Part OscOverlay::hitTest(double x, double y) const {
    if (!rect.contains(x, y)) return Part::None;
    const Part parts[] = {Part::PrevKey, Part::Prev, Part::Play, Part::Next, Part::NextKey, Part::Sidebar,
                          Part::FullScreen, Part::Mute, Part::Volume, Part::Speed, Part::LeftLabel,
                          Part::RightLabel, Part::SeekBar};
    for (Part p : parts) {
        if (!isPartVisible(p)) continue;
        RectD r = partRect(p);
        if (p == Part::Volume) { // easier to grab
            r.y -= 4;
            r.h += 8;
        }
        if (r.contains(x, y)) return p;
    }
    return Part::Background;
}

RectD OscOverlay::seekTrack() const {
    RectD s = partRect(Part::SeekBar);
    return {s.x + 6, s.y + s.h / 2 - 2, s.w - 12, 4};
}

double OscOverlay::xForFrame(int frame) const {
    RectD t = seekTrack();
    if (frameCount <= 1) return t.x;
    return t.x + t.w * seekShare() * double(frame) / double(frameCount - 1);
}

int OscOverlay::frameAtX(double x) const {
    RectD t = seekTrack();
    double share = seekShare(), u = (x - t.x) / t.w;
    if (share < 1 && u > share) return frameCount; // not indexed that far yet
    if (frameCount <= 1 || share <= 0) return 0;
    return std::clamp(int(std::lround(u / share * double(frameCount - 1))), 0, frameCount - 1);
}

double OscOverlay::volumeAt(double x) const {
    RectD r = partRect(Part::Volume);
    return std::clamp((x - r.x - 4) / (r.w - 8), 0.0, 1.0);
}

wxString OscOverlay::tooltip(Part p) const {
#if defined(__WXOSX__)
    const char *fs = "Full screen (⌃⌘F)", *sb = "Frame info sidebar (⌘I)", *vol = "Volume (⌘↑ / ⌘↓)",
               *pk = "Previous keyframe (⌥←)", *nk = "Next keyframe (⌥→)",
               *pf = "Previous frame ( , )   ⇧← previous changed frame",
               *nf = "Next frame ( . )   ⇧→ next changed frame", *sp = "Playback speed ( [ ] to change, ⌫ to reset )";
#else
    const char *fs = "Full screen (F11)", *sb = "Frame info sidebar (Ctrl+I)", *vol = "Volume (Ctrl+Up / Ctrl+Down)",
               *pk = "Previous keyframe (Alt+Left)", *nk = "Next keyframe (Alt+Right)",
               *pf = "Previous frame ( , )   Shift+Left: previous changed frame",
               *nf = "Next frame ( . )   Shift+Right: next changed frame",
               *sp = "Playback speed ( [ ] to change, Backspace to reset )";
#endif
    switch (p) {
    case Part::PrevKey: return wxString::FromUTF8(pk);
    case Part::Prev: return wxString::FromUTF8(pf);
    case Part::Play: return "Play / Pause (Space)";
    case Part::Next: return wxString::FromUTF8(nf);
    case Part::NextKey: return wxString::FromUTF8(nk);
    case Part::Sidebar: return wxString::FromUTF8(sb);
    case Part::FullScreen: return wxString::FromUTF8(fs);
    case Part::Mute: return audioAvailable ? "Mute (M)" : "No audio track";
    case Part::Volume: return wxString::FromUTF8(vol);
    case Part::Speed: return wxString::FromUTF8(sp);
    case Part::LeftLabel: return wxString::FromUTF8("Click: frame number ↔ time");
    case Part::RightLabel: return wxString::FromUTF8("Click: total ↔ remaining");
    default: return {};
    }
}

namespace {

enum class Icon { Play, Pause, PrevFrame, NextFrame, PrevKey, NextKey, Sidebar, FullScreen, ExitFullScreen,
                  Speaker1, Speaker2, Speaker3, SpeakerOff, Close };

void drawIcon(wxGraphicsContext *gc, Icon icon, const RectD &r, double s, wxColour c) {
    const double ox = r.x + (r.w - s) / 2, oy = r.y + (r.h - s) / 2;
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(c));
    auto tri = [&](double x0, double y0, double x1, double y1, bool right) {
        wxGraphicsPath p = gc->CreatePath();
        if (right) {
            p.MoveToPoint(ox + x0, oy + y0);
            p.AddLineToPoint(ox + x1, oy + (y0 + y1) / 2);
            p.AddLineToPoint(ox + x0, oy + y1);
        } else {
            p.MoveToPoint(ox + x1, oy + y0);
            p.AddLineToPoint(ox + x0, oy + (y0 + y1) / 2);
            p.AddLineToPoint(ox + x1, oy + y1);
        }
        p.CloseSubpath();
        gc->FillPath(p);
    };
    auto bar = [&](double x, double y, double w, double h) { gc->DrawRoundedRectangle(ox + x, oy + y, w, h, w / 3); };
    auto speaker = [&] {
        wxGraphicsPath p = gc->CreatePath();
        p.MoveToPoint(ox + s * 0.08, oy + s * 0.36);
        p.AddLineToPoint(ox + s * 0.28, oy + s * 0.36);
        p.AddLineToPoint(ox + s * 0.52, oy + s * 0.14);
        p.AddLineToPoint(ox + s * 0.52, oy + s * 0.86);
        p.AddLineToPoint(ox + s * 0.28, oy + s * 0.64);
        p.AddLineToPoint(ox + s * 0.08, oy + s * 0.64);
        p.CloseSubpath();
        gc->FillPath(p);
    };
    auto stroke = [&](double width) {
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c).Width(width).Cap(wxCAP_ROUND).Join(wxJOIN_ROUND)));
    };
    auto waves = [&](int n) {
        stroke(std::max(1.2, s * 0.09));
        for (int k = 1; k <= n; k++) {
            double rr = s * (0.14 + 0.16 * k);
            wxGraphicsPath p = gc->CreatePath();
            p.AddArc(ox + s * 0.52, oy + s * 0.5, rr, -40 * M_PI / 180, 40 * M_PI / 180, true);
            gc->StrokePath(p);
        }
    };
    auto line = [&](double x0, double y0, double x1, double y1) { gc->StrokeLine(ox + x0, oy + y0, ox + x1, oy + y1); };
    switch (icon) {
    case Icon::Play: tri(s * 0.18, s * 0.08, s * 0.92, s * 0.92, true); break;
    case Icon::Pause:
        bar(s * 0.18, s * 0.1, s * 0.22, s * 0.8);
        bar(s * 0.6, s * 0.1, s * 0.22, s * 0.8);
        break;
    case Icon::PrevFrame:
        bar(s * 0.08, s * 0.14, s * 0.14, s * 0.72);
        tri(s * 0.3, s * 0.14, s * 0.92, s * 0.86, false);
        break;
    case Icon::NextFrame:
        tri(s * 0.08, s * 0.14, s * 0.7, s * 0.86, true);
        bar(s * 0.78, s * 0.14, s * 0.14, s * 0.72);
        break;
    case Icon::PrevKey:
        bar(s * 0.04, s * 0.14, s * 0.12, s * 0.72);
        tri(s * 0.18, s * 0.14, s * 0.58, s * 0.86, false);
        tri(s * 0.56, s * 0.14, s * 0.96, s * 0.86, false);
        break;
    case Icon::NextKey:
        tri(s * 0.04, s * 0.14, s * 0.44, s * 0.86, true);
        tri(s * 0.42, s * 0.14, s * 0.82, s * 0.86, true);
        bar(s * 0.84, s * 0.14, s * 0.12, s * 0.72);
        break;
    case Icon::Sidebar:
        stroke(std::max(1.2, s * 0.1));
        gc->DrawRoundedRectangle(ox + s * 0.06, oy + s * 0.14, s * 0.88, s * 0.72, s * 0.1);
        line(s * 0.64, s * 0.14, s * 0.64, s * 0.86);
        break;
    case Icon::FullScreen:
    case Icon::ExitFullScreen: {
        stroke(std::max(1.3, s * 0.11));
        bool out = icon == Icon::FullScreen;
        auto corner = [&](double cx, double cy, double dx, double dy) {
            double l = s * 0.3;
            if (out) {
                line(cx, cy, cx + dx * l, cy);
                line(cx, cy, cx, cy + dy * l);
            } else {
                double bx = cx + dx * l, by = cy + dy * l;
                line(bx, by, bx - dx * l, by);
                line(bx, by, bx, by - dy * l);
            }
        };
        corner(s * 0.08, s * 0.08, 1, 1);
        corner(s * 0.92, s * 0.08, -1, 1);
        corner(s * 0.08, s * 0.92, 1, -1);
        corner(s * 0.92, s * 0.92, -1, -1);
        break;
    }
    case Icon::Speaker1: speaker(); waves(1); break;
    case Icon::Speaker2: speaker(); waves(2); break;
    case Icon::Speaker3: speaker(); waves(3); break;
    case Icon::SpeakerOff:
        speaker();
        stroke(std::max(1.2, s * 0.09));
        line(s * 0.66, s * 0.34, s * 0.94, s * 0.66);
        line(s * 0.94, s * 0.34, s * 0.66, s * 0.66);
        break;
    case Icon::Close:
        stroke(std::max(1.2, s * 0.12));
        line(s * 0.18, s * 0.18, s * 0.82, s * 0.82);
        line(s * 0.82, s * 0.18, s * 0.18, s * 0.82);
        break;
    }
}

} // namespace

void OscOverlay::paint(wxGraphicsContext *gc, double w, double h) {
    hudPanel(gc, w, h, 10, 0.78);
    auto tint = [&](Part p, wxColour base, bool enabled = true) {
        if (!enabled) return wxColour(base.Red(), base.Green(), base.Blue(), 90);
        if (pressed == p && hover == p)
            return wxColour((unsigned char)(base.Red() * 0.7), (unsigned char)(base.Green() * 0.7),
                            (unsigned char)(base.Blue() * 0.7), base.Alpha());
        if (hover == p) return base;
        return wxColour(base.Red(), base.Green(), base.Blue(), (unsigned char)(base.Alpha() * 0.9));
    };
    auto icon = [&](Part p, Icon i, wxColour c = kWhite, bool enabled = true) {
        if (!isPartVisible(p)) return;
        drawIcon(gc, i, localRect(p), glyphSize(p), tint(p, c, enabled));
    };
    icon(Part::PrevKey, Icon::PrevKey);
    icon(Part::Prev, Icon::PrevFrame);
    icon(Part::Play, playing ? Icon::Pause : Icon::Play);
    icon(Part::Next, Icon::NextFrame);
    icon(Part::NextKey, Icon::NextKey);
    icon(Part::Sidebar, Icon::Sidebar, sidebarVisible ? kAccent : kWhite);
    icon(Part::FullScreen, fullScreen ? Icon::ExitFullScreen : Icon::FullScreen);
    Icon speaker = !audioAvailable || muted || volume == 0 ? Icon::SpeakerOff
                   : volume < 0.34                         ? Icon::Speaker1
                   : volume < 0.67                         ? Icon::Speaker2
                                                           : Icon::Speaker3;
    icon(Part::Mute, speaker, kWhite, audioAvailable);

    if (isPartVisible(Part::Volume)) {
        RectD r = localRect(Part::Volume);
        double cy = r.y + r.h / 2, x0 = r.x + 4, x1 = r.right() - 4;
        double kx = x0 + (x1 - x0) * std::clamp(volume, 0.0, 1.0);
        double a = audioAvailable ? 1.0 : 0.35;
        fillRounded(gc, x0, cy - 1.5, x1 - x0, 3, 1.5, white(0.24 * a));
        fillRounded(gc, x0, cy - 1.5, kx - x0, 3, 1.5, white(0.8 * a));
        gc->SetBrush(wxBrush(white(a)));
        gc->DrawEllipse(kx - 4.5, cy - 4.5, 9, 9);
    }
    if (isPartVisible(Part::Speed)) {
        RectD r = localRect(Part::Speed);
        wxColour c = std::fabs(speed) == 1 && speed > 0 ? kWhite : kYellow;
        gc->SetFont(makeFont(gc, 12, FontKind::Mono, true, hover == Part::Speed ? c : wxColour(c.Red(), c.Green(), c.Blue(), 235)));
        wxString s = speedText(speed);
        double tw = 0, th = 0;
        gc->GetTextExtent(s, &tw, &th);
        gc->DrawText(s, r.x + (r.w - tw) / 2, r.y + (r.h - th) / 2);
    }
    // Labels
    for (Part p : {Part::LeftLabel, Part::RightLabel}) {
        RectD r = localRect(p);
        // A narrow controller shrinks the text rather than cutting "-00:00:00.000" short.
        const wxString &full = p == Part::LeftLabel ? leftLabel : rightLabel;
        double px = 11, fw = measureText(full, px, FontKind::Mono, false).x;
        if (fw > r.w) px = std::max(9.0, std::floor(px * r.w / fw * 10) / 10);
        gc->SetFont(makeFont(gc, px, FontKind::Mono, false, white(0.85)));
        wxString s = elide(gc, full, r.w);
        double tw = 0, th = 0;
        gc->GetTextExtent(s, &tw, &th);
        double x = p == Part::LeftLabel ? r.right() - tw : r.x;
        gc->DrawText(s, x, r.y + (r.h - th) / 2);
    }
    // Seek bar
    RectD sb = localRect(Part::SeekBar);
    RectD t{sb.x + 6, sb.y + sb.h / 2 - 2, sb.w - 12, 4};
    const double share = seekShare();
    auto xFor = [&](int f) { return frameCount <= 1 ? t.x : t.x + t.w * share * double(f) / double(frameCount - 1); };
    fillRounded(gc, t.x, t.y, t.w, t.h, 2, white(0.2));
    // Still indexing: the part of the file that can be reached already.
    if (indexedShare >= 0) fillRounded(gc, t.x, t.y, std::max(t.h, t.w * share), t.h, 2, white(0.32));
    if (frameCount > 0) {
        // Decoded frames (instantly viewable)
        for (auto [a, b] : cachedRanges) {
            double x0 = xFor(a) - 0.5, x1 = xFor(b) + 0.5;
            fillRect(gc, x0, t.y, std::max(x1 - x0, 1.0), t.h, wxColour(64, 200, 224, 191));
        }
        double px = xFor(position);
        fillRounded(gc, t.x, t.y, std::max(px - t.x, 0.0), t.h, 2, white(0.45));
        // Keyframes (when not too dense to read)
        if (!keyframes.empty() && double(keyframes.size()) < t.w / 4)
            for (int k : keyframes) fillRect(gc, xFor(k) - 0.5, t.bottom() + 2, 1, 3, white(0.55));
        if (seekHover >= 0 && seekHover < frameCount) fillRect(gc, xFor(seekHover) - 0.5, t.y - 3, 1, t.h + 6, white(0.7));
        // Knob
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(wxColour(0, 0, 0, 90)));
        gc->DrawEllipse(px - 6, t.y + t.h / 2 + 1 - 6, 12, 12);
        gc->SetBrush(wxBrush(kWhite));
        gc->DrawEllipse(px - 5.5, t.y + t.h / 2 - 5.5, 11, 11);
    }
}

// MARK: OSD

void OsdOverlay::set(const wxString &t, const wxString &s, double p, double maxWidth) {
    text = t;
    sub = s;
    progress = p;
    SizeD m = measureText(text, 22, FontKind::Mono), ms = measureText(sub, 12, FontKind::Mono);
    double mh = measureText("Ag", 22, FontKind::Mono).y, sh = measureText("Ag", 12, FontKind::Mono).y;
    double w = std::max({180.0, std::ceil(m.x) + 28, sub.empty() ? 0.0 : std::ceil(ms.x) + 28});
    double h = 9 + mh + (sub.empty() ? 0 : 3 + sh) + (progress >= 0 ? 3 + 6 : 0) + 10;
    rect.w = std::max(60.0, std::min(w, maxWidth));
    rect.h = std::ceil(h);
    setNeedsRender();
}

void OsdOverlay::paint(wxGraphicsContext *gc, double w, double h) {
    (void)h;
    gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(255, 255, 255, 28)).Width(1)));
    gc->SetBrush(wxBrush(wxColour(24, 24, 26, 200)));
    gc->DrawRoundedRectangle(0.5, 0.5, w - 1, h - 1, 8);
    double y = 9;
    gc->SetFont(makeFont(gc, 22, FontKind::Mono, false, kWhite));
    double tw = 0, th = 0;
    gc->GetTextExtent("Ag", &tw, &th);
    gc->DrawText(elide(gc, text, w - 28), 14, y);
    y += th;
    if (!sub.empty()) {
        y += 3;
        gc->SetFont(makeFont(gc, 12, FontKind::Mono, false, white(0.75)));
        gc->GetTextExtent("Ag", &tw, &th);
        gc->DrawText(elide(gc, sub, w - 28), 14, y);
        y += th;
    }
    if (progress >= 0) {
        y += 3;
        fillRounded(gc, 14, y, w - 28, 6, 3, white(0.2));
        fillRounded(gc, 14, y, std::max(6.0, (w - 28) * std::clamp(progress, 0.0, 1.0)), 6, 3, white(0.85));
    }
}

// MARK: Info box

void InfoBoxOverlay::layout(double cw, double ch) {
    double tw = measureText(text, 13, FontKind::UI).x, fh = measureText("Ag", 13, FontKind::UI).y;
    double w = std::max(std::ceil(tw) + 32 + (busy ? 26 : 0), progress >= 0 ? 308.0 : 0.0);
    double h = progress >= 0 ? 18 + fh + 10 + 6 + 18 : 10 + std::max(fh, 18.0) + 10;
    w = std::max(80.0, std::min(w, cw - 40));
    RectD r{std::floor((cw - w) / 2), std::floor((ch - h) / 2), w, std::ceil(h)};
    if (r.x != rect.x || r.y != rect.y || r.w != rect.w || r.h != rect.h) {
        rect = r;
        setNeedsRender();
    }
}

void InfoBoxOverlay::paint(wxGraphicsContext *gc, double w, double h) {
    hudPanel(gc, w, h, 10, 0.82);
    gc->SetFont(makeFont(gc, 13, FontKind::UI, false, kWhite));
    double tw = 0, th = 0;
    if (progress >= 0) {
        wxString s = elide(gc, text, w - 32);
        gc->GetTextExtent(s, &tw, &th);
        gc->DrawText(s, (w - tw) / 2, 18);
        double by = 18 + th + 10;
        fillRounded(gc, 24, by, w - 48, 6, 3, white(0.2));
        fillRounded(gc, 24, by, (w - 48) * std::clamp(progress, 0.0, 1.0), 6, 3, kAccent);
        return;
    }
    double x = 16;
    if (busy) {
        double cx = x + 8, cy = h / 2;
        for (int k = 0; k < 12; k++) {
            wxColour c(255, 255, 255, (unsigned char)(40 + ((k - spin + 12) % 12) * 18));
            gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c).Width(2).Cap(wxCAP_ROUND)));
            double a = k * M_PI / 6;
            gc->StrokeLine(cx + std::cos(a) * 4, cy + std::sin(a) * 4, cx + std::cos(a) * 7.5, cy + std::sin(a) * 7.5);
        }
        x += 26;
    }
    wxString s = elide(gc, text, w - x - 16, true);
    gc->GetTextExtent(s, &tw, &th);
    gc->DrawText(s, x, (h - th) / 2);
}

// MARK: Seek tip

void SeekTipOverlay::place(double x, double oscTop, double cw) {
    SizeD s = measureText(text, 11, FontKind::Mono);
    double w = std::ceil(s.x) + 14, h = std::ceil(s.y) + 6;
    double left = std::clamp(x - w / 2, 4.0, std::max(4.0, cw - w - 4));
    rect = {std::round(left), std::round(oscTop - h - 6), w, h};
    setNeedsRender();
}

void SeekTipOverlay::paint(wxGraphicsContext *gc, double w, double h) {
    hudPanel(gc, w, h, 5, 0.86);
    gc->SetFont(makeFont(gc, 11, FontKind::Mono, false, kWhite));
    gc->DrawText(text, 7, 3);
}

// MARK: Jump panel

void JumpOverlay::place(double cw, double top) {
    double fieldH = std::ceil(measureText("Ag", 15, FontKind::Mono).y) + 8;
    double titleH = std::ceil(measureText("Ag", 11, FontKind::UI, true).y);
    double w = 300 + 28, h = 12 + titleH + 6 + fieldH + 14;
    rect = {std::floor((cw - w) / 2), top, w, h};
    setNeedsRender();
}

namespace {
constexpr double kFieldX = 14, kFieldW = 300, kTextInset = 8, kFieldFont = 15;
double fieldTop() { return 12 + std::ceil(measureText("Ag", 11, FontKind::UI, true).y) + 6; }
double fieldHeight() { return std::ceil(measureText("Ag", kFieldFont, FontKind::Mono).y) + 8; }
double prefixWidth(const wxString &s, int from, int to) {
    return to <= from ? 0 : measureText(s.Mid(size_t(from), size_t(to - from)), kFieldFont, FontKind::Mono).x;
}
bool isWordChar(wxUniChar c) { return wxIsalnum(c) || c == '.'; }
} // namespace

void JumpOverlay::clear() {
    text.clear();
    caret = anchor = firstVisible_ = 0;
}

void JumpOverlay::selectAll() {
    anchor = 0;
    caret = int(text.length());
}

void JumpOverlay::insert(const wxString &s) {
    int a = selectionStart(), b = selectionEnd();
    wxString t = s;
    if (int(text.length()) - (b - a) + int(t.length()) > 200) t = t.Left(size_t(std::max(0, 200 - int(text.length()) + (b - a))));
    text = text.Left(size_t(a)) + t + text.Mid(size_t(b));
    caret = anchor = a + int(t.length());
}

void JumpOverlay::deleteBackward(bool word) {
    if (hasSelection()) return insert("");
    if (caret == 0) return;
    anchor = word ? wordLeft() : caret - 1;
    insert("");
}

void JumpOverlay::deleteForward() {
    if (hasSelection()) return insert("");
    if (caret >= int(text.length())) return;
    anchor = caret + 1;
    insert("");
}

void JumpOverlay::moveTo(int i, bool extend) {
    caret = std::clamp(i, 0, int(text.length()));
    if (!extend) anchor = caret;
}

int JumpOverlay::wordLeft() const {
    int i = caret;
    while (i > 0 && !isWordChar(text[size_t(i - 1)])) i--;
    while (i > 0 && isWordChar(text[size_t(i - 1)])) i--;
    return i;
}

int JumpOverlay::wordRight() const {
    int i = caret, n = int(text.length());
    while (i < n && !isWordChar(text[size_t(i)])) i++;
    while (i < n && isWordChar(text[size_t(i)])) i++;
    return i;
}

RectD JumpOverlay::fieldRect() const { return {kFieldX, fieldTop(), kFieldW, fieldHeight()}; }

int JumpOverlay::indexAt(double localX) const {
    double x = localX - (kFieldX + kTextInset);
    int n = int(text.length()), first = std::min(firstVisible_, n);
    for (int i = first; i < n; i++) {
        double a = prefixWidth(text, first, i), b = prefixWidth(text, first, i + 1);
        if (x < (a + b) / 2) return i;
    }
    return n;
}

void JumpOverlay::paint(wxGraphicsContext *gc, double w, double h) {
    (void)h;
    hudPanel(gc, w, h, 10, 0.86);
    gc->SetFont(makeFont(gc, 11, FontKind::UI, true, white(0.6)));
    gc->DrawText("GO TO FRAME", 14, 12);
    const RectD f = fieldRect();
    gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(255, 255, 255, focused ? 50 : 30)).Width(1)));
    gc->SetBrush(wxBrush(wxColour(255, 255, 255, 24)));
    gc->DrawRoundedRectangle(f.x + 0.5, f.y + 0.5, f.w - 1, f.h - 1, 6);
    const double tx = f.x + kTextInset, ty = f.y + 4, fh = f.h - 8, room = f.w - 2 * kTextInset - 2;
    const bool showCaret = focused && caretOn;
    if (text.empty()) {
        gc->SetFont(makeFont(gc, kFieldFont, FontKind::Mono, false, white(0.35)));
        gc->DrawText(elide(gc, "frame number, 1:23.456 or 83.4s", f.w - 2 * kTextInset), tx, ty);
        if (showCaret) fillRect(gc, tx, ty + 1, 1.5, fh - 2, kWhite);
        return;
    }
    // Scroll so that the caret stays visible.
    const int n = int(text.length());
    firstVisible_ = std::clamp(firstVisible_, 0, n);
    if (caret < firstVisible_) firstVisible_ = caret;
    while (firstVisible_ < caret && prefixWidth(text, firstVisible_, caret) > room) firstVisible_++;
    int last = n;
    while (last > caret && prefixWidth(text, firstVisible_, last) > room) last--;
    gc->Clip(f.x + 2, f.y, f.w - 4, f.h);
    if (hasSelection()) {
        int a = std::max(selectionStart(), firstVisible_), b = std::min(selectionEnd(), last);
        if (b > a) {
            double x0 = tx + prefixWidth(text, firstVisible_, a), x1 = tx + prefixWidth(text, firstVisible_, b);
            fillRounded(gc, x0 - 1, ty, x1 - x0 + 2, fh, 2, focused ? kAccent : white(0.25));
        }
    }
    gc->SetFont(makeFont(gc, kFieldFont, FontKind::Mono, false, kWhite));
    gc->DrawText(text.Mid(size_t(firstVisible_), size_t(last - firstVisible_)), tx, ty);
    if (showCaret && !hasSelection()) fillRect(gc, tx + prefixWidth(text, firstVisible_, caret) - 0.5, ty + 1, 1.5, fh - 2, kWhite);
    gc->ResetClip();
}

// MARK: Title shade

void ShadeOverlay::paint(wxGraphicsContext *gc, double w, double h) {
    fillRect(gc, 0, 0, w, h, wxColour(0, 0, 0, 140));
}

} // namespace tp
