#pragma once
// Strings between the UTF-8 core and wxWidgets, and formatting shared by the windows.

#include <wx/filename.h>
#include <wx/string.h>
#include <wx/uilocale.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace tp {

inline wxString W(const std::string &s) { return wxString::FromUTF8(s.data(), s.size()); }
inline std::string U(const wxString &s) { return s.utf8_string(); }
inline std::vector<std::string> U(const std::vector<wxString> &v) {
    std::vector<std::string> out;
    out.reserve(v.size());
    for (const wxString &s : v) out.push_back(U(s));
    return out;
}
inline wxString utf8(const char *s) { return wxString::FromUTF8(s); }
inline const wxString &dash() {
    static const wxString d = wxString::FromUTF8("–");
    return d;
}

/// "01:23:45.678"
inline wxString formatTime(double t) {
    bool neg = t < 0;
    int64_t ms = std::llround(std::fabs(t) * 1000);
    long long h = ms / 3600000, m = (ms / 60000) % 60, s = (ms / 1000) % 60, f = ms % 1000;
    return wxString::Format("%s%02lld:%02lld:%02lld.%03lld", neg ? "-" : "", h, m, s, f);
}

/// Byte counts formatted like Foundation's ByteCountFormatter: "512 bytes", "12 KB",
/// "123.5 MB", "1.23 GB". File sizes use 1000-based units (like the Finder), memory 1024-based.
inline wxString bytesString(int64_t b, bool memory = false) {
    if (b == 0) return "Zero KB";
    const double k = memory ? 1024 : 1000;
    if (std::llabs(b) < k) return b == 1 ? wxString("1 byte") : wxString::Format("%lld bytes", (long long)b);
    const char *units[] = {"KB", "MB", "GB", "TB", "PB"};
    double v = double(b);
    int u = -1;
    while (std::fabs(v) >= k && u < 4) {
        v /= k;
        u++;
    }
    int digits = u == 0 ? 0 : u == 1 ? 1 : 2; // KB whole, MB one decimal, larger two
    double p = std::pow(10.0, digits);
    v = std::round(v * p) / p;
    if (std::fabs(v) >= k && u < 4) { // 999.96 KB -> 1 MB
        v /= k;
        u++;
        digits = u == 1 ? 1 : 2;
    }
    wxString s = wxString::Format("%.*f", digits, v);
    if (s.Contains(".")) {
        while (s.EndsWith("0")) s.RemoveLast();
        if (s.EndsWith(".")) s.RemoveLast();
    }
    return s + " " + units[u];
}

/// ISO 639-2 (three letters, as stored in media files) -> ISO 639-1 for the common languages.
inline wxString languageCode2(const wxString &code) {
    static const char *table[][2] = {
        {"eng", "en"}, {"kor", "ko"}, {"jpn", "ja"}, {"chi", "zh"}, {"zho", "zh"}, {"fre", "fr"}, {"fra", "fr"},
        {"ger", "de"}, {"deu", "de"}, {"spa", "es"}, {"ita", "it"}, {"rus", "ru"}, {"por", "pt"}, {"dut", "nl"},
        {"nld", "nl"}, {"swe", "sv"}, {"nor", "no"}, {"nob", "nb"}, {"dan", "da"}, {"fin", "fi"}, {"pol", "pl"},
        {"tur", "tr"}, {"ara", "ar"}, {"heb", "he"}, {"hin", "hi"}, {"tha", "th"}, {"vie", "vi"}, {"ind", "id"},
        {"may", "ms"}, {"msa", "ms"}, {"gre", "el"}, {"ell", "el"}, {"cze", "cs"}, {"ces", "cs"}, {"hun", "hu"},
        {"ukr", "uk"}, {"rum", "ro"}, {"ron", "ro"}, {"bul", "bg"}, {"hrv", "hr"}, {"srp", "sr"}, {"slo", "sk"},
        {"slk", "sk"}, {"slv", "sl"}, {"est", "et"}, {"lav", "lv"}, {"lit", "lt"}, {"ice", "is"}, {"isl", "is"},
        {"per", "fa"}, {"fas", "fa"}, {"cat", "ca"}, {"baq", "eu"}, {"eus", "eu"}, {"glg", "gl"}, {"fil", "tl"},
        {"tgl", "tl"}, {"ben", "bn"}, {"tam", "ta"}, {"tel", "te"}, {"urd", "ur"},
    };
    wxString c = code.Lower();
    for (auto &p : table)
        if (c == p[0]) return p[1];
    return c;
}

/// "Korean" for "ko", "kor" or "ko-KR"; the code itself when unknown.
inline wxString languageName(const wxString &code) {
    if (code.empty()) return {};
    wxString c2 = languageCode2(code.BeforeFirst('-').BeforeFirst('_'));
    if (const wxLanguageInfo *info = wxUILocale::FindLanguageInfo(c2)) {
        wxString d = info->Description;
        // "Korean (Korea)" style descriptions: keep the language.
        if (d.Contains(" (")) d = d.BeforeFirst('(').Trim();
        return d;
    }
    return code;
}

inline wxString fileNameOf(const wxString &path) { return wxFileName(path).GetFullName(); }

} // namespace tp
