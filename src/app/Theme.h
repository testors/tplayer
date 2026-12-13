#pragma once
// Colours and fonts of TPlayer's dark, video-first windows.

#include <wx/colour.h>
#include <wx/font.h>
#include <wx/settings.h>

#include <algorithm>
#include <cmath>

namespace tp::theme {

inline wxColour accent() { return wxColour(10, 132, 255); }
inline wxColour white(double a) {
    return wxColour(255, 255, 255, (unsigned char)std::lround(std::clamp(a, 0.0, 1.0) * 255));
}
/// White text dimmed onto a dark background (for controls that ignore alpha).
inline wxColour grey(double a, int bg = 30) {
    int v = int(std::lround(bg + (255 - bg) * std::clamp(a, 0.0, 1.0)));
    return wxColour((unsigned char)v, (unsigned char)v, (unsigned char)v);
}
inline wxColour sidebarBackground() { return wxColour(30, 30, 32); }
inline wxColour windowBackground() { return wxColour(37, 37, 40); }

/// Sizes are macOS points; other systems use slightly smaller point sizes for the same look.
inline double points(double macPoints) {
#if defined(__WXOSX__)
    return macPoints;
#else
    return macPoints * 0.8;
#endif
}

inline wxFont font(double size, bool bold = false) {
    wxFont f = wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT);
    f.SetFractionalPointSize(points(size));
    if (bold) f.SetWeight(wxFONTWEIGHT_SEMIBOLD);
    return f;
}

inline wxFont monoFont(double size, bool bold = false) {
#if defined(__WXOSX__)
    wxFont f(wxFontInfo(points(size)).FaceName("Menlo"));
#elif defined(__WXMSW__)
    wxFont f(wxFontInfo(points(size)).FaceName("Consolas"));
#else
    wxFont f(wxFontInfo(points(size)).Family(wxFONTFAMILY_TELETYPE));
#endif
    if (bold) f.SetWeight(wxFONTWEIGHT_SEMIBOLD);
    return f;
}

} // namespace tp::theme
