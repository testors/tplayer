#include "Subtitles.h"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>

#include "MediaIndex.h"
#include "Util.h"
#include "VideoSource.h"

namespace tp {

SubtitleSource::SubtitleSource(VDSubSource *h, const std::string &f) : handle(h), file(f) {
    int n = vd_sub_source_count(h);
    for (int i = 0; i < n; i++) {
        VDSubStreamInfo si;
        vd_sub_source_stream(h, i, &si);
        SubtitleStream s;
        s.position = i;
        s.streamIndex = si.stream_index;
        s.isBitmap = si.bitmap != 0;
        s.isDefault = (si.flags & VD_SUB_DEFAULT) != 0;
        s.isForced = (si.flags & VD_SUB_FORCED) != 0;
        s.isHearingImpaired = (si.flags & VD_SUB_HEARING_IMPAIRED) != 0;
        s.codec = si.codec;
        s.language = si.language;
        s.title = si.title;
        s.packetCount = si.packets;
        streams.push_back(s);
    }
}

SubtitleSource::~SubtitleSource() { vd_sub_source_free(handle); }

const std::vector<std::string> &SubtitleSource::fileExtensions() {
    static const std::vector<std::string> e = {"srt", "ass", "ssa", "vtt", "webvtt", "smi", "sami", "sub",
                                               "idx", "sup", "mpl", "jss", "rt",  "pjs",    "txt"};
    return e;
}

bool SubtitleSource::isSubtitleFile(const std::string &path) {
    const auto &e = fileExtensions();
    return std::find(e.begin(), e.end(), fileExtension(path)) != e.end();
}

static bool isTextExtension(const std::string &ext) {
    static const std::vector<std::string> e = {"srt", "ass", "ssa", "vtt", "webvtt", "smi", "sami",
                                               "sub", "mpl", "jss", "rt",  "pjs",    "txt"};
    return std::find(e.begin(), e.end(), ext) != e.end();
}

// MARK: Text encoding detection

namespace {

std::u32string codePoints(const std::string &utf8) {
    std::u32string out;
    out.reserve(utf8.size());
    const auto *p = reinterpret_cast<const unsigned char *>(utf8.data());
    for (size_t i = 0; i < utf8.size();) {
        unsigned char c = p[i];
        int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : 4;
        char32_t cp = len == 1 ? c : c & (len == 2 ? 0x1F : len == 3 ? 0x0F : 0x07);
        for (int k = 1; k < len && i + size_t(k) < utf8.size(); k++) cp = (cp << 6) | (p[i + size_t(k)] & 0x3F);
        i += size_t(len);
        out.push_back(cp);
    }
    return out;
}

bool isAsciiLetter(char32_t c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

// ---- Double-byte (CJK) code pages

/// Share of the non-ASCII characters that fall in the ranges a language uses.
double scriptShare(const std::u32string &s, bool (*ok)(char32_t)) {
    size_t total = 0, good = 0;
    for (char32_t cp : s) {
        if (cp < 0x80) continue;
        total++;
        // Punctuation and symbols common in any subtitle (CJK punctuation, full-width forms, quotes, ...).
        if ((cp >= 0x2000 && cp <= 0x206F) || (cp >= 0x3000 && cp <= 0x303F) || (cp >= 0xFF00 && cp <= 0xFFEF) ||
            cp == 0x266A || cp == 0x266B || cp == 0xB7 || ok(cp))
            good++;
    }
    return total == 0 ? 1.0 : double(good) / double(total);
}

bool hangul(char32_t c) { return (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F); }
bool japanese(char32_t c) { return (c >= 0x3040 && c <= 0x30FF) || (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF); }
bool chinese(char32_t c) { return (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0x3400 && c <= 0x4DBF) || (c >= 0xF900 && c <= 0xFAFF); }

/// Single-byte text that a double-byte code page happened to accept: the "ideographs" sit between
/// ASCII letters (an accented letter + the next letter of a European word), or most of it is
/// half-width katakana (Shift_JIS reads the bytes A1-DF of Cyrillic, Greek, Thai, ... text as those).
bool looksMisread(const std::u32string &s) {
    size_t wide = 0, besideLatin = 0, halfwidth = 0;
    for (size_t i = 0; i < s.size(); i++) {
        char32_t c = s[i];
        if (c < 0x80) continue;
        if (c >= 0xFF61 && c <= 0xFF9F) {
            halfwidth++;
            continue;
        }
        wide++;
        if ((i > 0 && isAsciiLetter(s[i - 1])) || (i + 1 < s.size() && isAsciiLetter(s[i + 1]))) besideLatin++;
    }
    return besideLatin * 4 > wide || halfwidth > wide;
}

/// The CJK code pages accept each other's bytes, so a decoding must also read like its language.
enum class CjkLanguage { Korean, Japanese, Chinese };

/// Korean: nearly every character is in KS X 1001 (both bytes >= A1); Shift_JIS text read as CP949
/// is made of the rare extension syllables.
double ksx1001Share(const std::string &bytes) {
    size_t total = 0, base = 0;
    for (size_t i = 0; i + 1 < bytes.size(); i++) {
        auto lead = static_cast<unsigned char>(bytes[i]);
        if (lead < 0x80) continue;
        auto trail = static_cast<unsigned char>(bytes[++i]);
        total++;
        if (lead >= 0xA1 && trail >= 0xA1) base++;
    }
    return total == 0 ? 1.0 : double(base) / double(total);
}

/// Korean: syllables rather than lone jamo (EUC-JP hiragana falls on the KS X 1001 jamo row).
double syllableShare(const std::u32string &s) {
    size_t all = 0, syllables = 0;
    for (char32_t c : s) {
        if (!hangul(c)) continue;
        all++;
        if (c >= 0xAC00 && c <= 0xD7A3) syllables++;
    }
    return all == 0 ? 1.0 : double(syllables) / double(all);
}

/// Japanese: kana among the Japanese characters (Korean or Chinese read as Japanese has none).
double kanaShare(const std::u32string &s) {
    size_t all = 0, kana = 0;
    for (char32_t c : s) {
        if (!japanese(c)) continue;
        all++;
        if (c >= 0x3040 && c <= 0x30FF) kana++;
    }
    return all == 0 ? 1.0 : double(kana) / double(all);
}

/// Chinese: the most frequent characters (simplified and traditional) among the ideographs.
double frequentHanziShare(const std::u32string &s) {
    static constexpr std::u32string_view frequent =
        U"的一是不了在人有我他这這个個们們中来來上大为為和国國地到以说說时時要就出会會可也你对對生能而子那得于"
        U"着著下自之年过過发發后後作里裡用道行所然家种種事成方多经經么麼去法学學如都同现現当當没沒动動面起看定天分"
        U"还還进進好小部其些主样樣理心她本前开開但因只从從想实實吗嗎吧呢啊呀哦嗯什谁誰怎知让讓走做再真太快点點跟把被"
        U"给給很别別叫听聽等回吃";
    size_t all = 0, hits = 0;
    for (char32_t c : s) {
        if (!chinese(c)) continue;
        all++;
        if (frequent.find(c) != std::u32string_view::npos) hits++;
    }
    return all == 0 ? 1.0 : double(hits) / double(all);
}

bool readsAs(CjkLanguage language, const std::string &bytes, const std::u32string &text) {
    if (looksMisread(text)) return false;
    switch (language) {
    case CjkLanguage::Korean:
        return scriptShare(text, hangul) >= 0.75 && ksx1001Share(bytes) >= 0.5 && syllableShare(text) >= 0.7;
    case CjkLanguage::Japanese: return scriptShare(text, japanese) >= 0.85 && kanaShare(text) >= 0.25;
    case CjkLanguage::Chinese: return scriptShare(text, chinese) >= 0.85 && frequentHanziShare(text) >= 0.12;
    }
    return false;
}

// ---- UTF-16 without a byte order mark

/// Subtitle text (time codes, digits, line breaks, Latin letters) has many characters below U+0100,
/// whose high byte is zero; legacy 8-bit text and UTF-8 have no zero bytes at all.
std::optional<std::string> bomlessUtf16(const std::string &data) {
    size_t n = data.size() / 2, zeroEven = 0, zeroOdd = 0;
    if (n < 4) return std::nullopt;
    for (size_t i = 0; i < 2 * n; i += 2) {
        if (data[i] == 0) zeroEven++;
        if (data[i + 1] == 0) zeroOdd++;
    }
    const size_t enough = std::max<size_t>(1, n / 5);
    const char *charset = nullptr;
    if (zeroOdd >= enough && zeroEven * 16 <= zeroOdd) charset = "UTF-16LE";
    else if (zeroEven >= enough && zeroOdd * 16 <= zeroEven) charset = "UTF-16BE";
    if (!charset) return std::nullopt;
    auto s = convertToUtf8(data, charset);
    if (!s) return std::nullopt;
    for (char c : *s)
        if (static_cast<unsigned char>(c) < 0x20 && c != '\t' && c != '\n' && c != '\r') return std::nullopt;
    return s;
}

// ---- Single-byte code pages
// Every byte is a character in most of them, so each candidate decoding is scored: no undefined
// bytes, its letters in the code page's script, words in one script and one case, the language's
// frequent letters, spelling rules of the script, no stray symbols inside words.

enum class Script { Latin, Cyrillic, Greek, Hebrew, Arabic, Thai };

/// Script of a non-ASCII letter.
std::optional<Script> letterScript(char32_t c) {
    if ((c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) || (c >= 0x1E00 && c <= 0x1EFF)) return Script::Latin;
    if (c >= 0x400 && c <= 0x4FF) return Script::Cyrillic;
    if (c >= 0x386 && c <= 0x3FF && c != 0x387) return Script::Greek;
    if ((c >= 0x5D0 && c <= 0x5EA) || (c >= 0x5F0 && c <= 0x5F2)) return Script::Hebrew;
    if ((c >= 0x620 && c <= 0x64A && c != 0x640) || (c >= 0x671 && c <= 0x6D3) || c == 0x6D5) return Script::Arabic;
    if ((c >= 0xE01 && c <= 0xE30) || c == 0xE32 || c == 0xE33 || (c >= 0xE40 && c <= 0xE45)) return Script::Thai;
    return std::nullopt;
}

bool isThaiMark(char32_t c) { return c == 0xE31 || (c >= 0xE34 && c <= 0xE3A) || (c >= 0xE47 && c <= 0xE4E); }

/// Marks combined with the letter before them (part of the word, not counted as letters).
bool isMark(char32_t c) {
    return (c >= 0x300 && c <= 0x36F) ||
           (c >= 0x591 && c <= 0x5C7 && c != 0x5BE && c != 0x5C0 && c != 0x5C3 && c != 0x5C6) ||
           (c >= 0x64B && c <= 0x65F) || c == 0x670 || isThaiMark(c);
}

bool isWordChar(char32_t c) { return isAsciiLetter(c) || isMark(c) || (c >= 0x80 && letterScript(c)); }

/// Punctuation and symbols normal in subtitles (any language).
bool isCommonSymbol(char32_t c) {
    switch (c) {
    case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA5: case 0xA9: case 0xAA: case 0xAB: case 0xAD:
    case 0xAE: case 0xB0: case 0xB4: case 0xB7: case 0xBA: case 0xBB: case 0xBF: case 0x384: case 0x385:
    case 0x387: case 0x5BE: case 0x5C0: case 0x5C3: case 0x5F3: case 0x5F4: case 0x60C: case 0x61B:
    case 0x61F: case 0x640: case 0xE3F: case 0xE46: case 0xE4F: case 0xE5A: case 0xE5B: case 0x20AA:
    case 0x20AB: case 0x20AC: case 0x2116: case 0x2122: case 0x266A: case 0x266B:
        return true;
    default:
        return (c >= 0x200B && c <= 0x2027) || (c >= 0x2030 && c <= 0x203A) || (c >= 0x660 && c <= 0x66D) ||
               (c >= 0x6F0 && c <= 0x6F9) || (c >= 0xE50 && c <= 0xE59);
    }
}

/// Symbols that may stand between two letters of a word (apostrophes, hyphens, dashes, ellipsis, ...).
bool joinsWords(char32_t c) {
    return c == 0x2018 || c == 0x2019 || c == 0xB4 || c == 0xB7 || c == 0xAD || c == 0x2010 || c == 0x2011 ||
           c == 0x2013 || c == 0x2014 || c == 0x2026 || c == 0x5BE || c == 0x5F3 || c == 0x5F4 || c == 0x640 ||
           (c >= 0x200B && c <= 0x200F);
}

/// Lower case of Latin, Greek and Cyrillic letters (others unchanged).
char32_t lowerOf(char32_t c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x410 && c <= 0x42F)) return c + 32;
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177) || (c >= 0x1E00 && c <= 0x1EFF)) return c | 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c & 1) ? c + 1 : c;
    if (c == 0x178) return 0xFF;
    if (c == 0x1A0 || c == 0x1AF) return c + 1; // Ơ Ư
    if (c >= 0x400 && c <= 0x40F) return c + 80;
    if ((c >= 0x460 && c <= 0x481) || (c >= 0x48A && c <= 0x4BF)) return c | 1;
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2) return c + 32;
    if (c == 0x386) return 0x3AC;
    if (c >= 0x388 && c <= 0x38A) return c + 37;
    if (c == 0x38C) return 0x3CC;
    if (c == 0x38E || c == 0x38F) return c + 63;
    return c;
}

/// A language written with a Latin code page: its non-ASCII letters (lower case).
struct Language {
    std::u32string_view letters;
    bool vietnamese = false; // also the precomposed letters with tone marks (U+1EA0-1EF9)
    bool has(char32_t lc) const {
        return letters.find(lc) != std::u32string_view::npos || (vietnamese && lc >= 0x1EA0 && lc <= 0x1EF9);
    }
};

struct CodePage {
    const char *charset;
    Script script;
    std::vector<Language> languages; // Latin code pages
    std::u32string_view frequent;    // Cyrillic, Greek: the letters most text is made of (lower case)
};

struct TextStats {
    bool invalid = false; // C1 controls or private-use characters: bytes the code page does not define
    int letters = 0;      // non-ASCII letters
    int inScript = 0;     // ... in the code page's script
    int mixed = 0;        // ... in words that also have ASCII letters
    int frequent = 0;     // ... among the language's most frequent letters
    int caseOk = 0;       // ... in words of one case (lower, UPPER or Capitalized)
    int violations = 0;   // spelling the script does not allow
    int odd = 0;          // unusual symbols, or symbols inside words
    int inLongWords = 0;  // ... in words of two or more such letters (not a lone "à" read as Cyrillic "а")
    int words = 0, foreignWords = 0;
    std::vector<int> languageHits;
};

bool isApostrophe(char32_t c) { return c == '\'' || c == 0x2019 || c == 0xB4; }

/// Greek final sigma, Hebrew final letters and the order of Thai vowels and tone marks.
int spellingViolations(const std::u32string &s, size_t a, size_t b, Script script) {
    int v = 0;
    for (size_t k = a; k < b; k++) {
        char32_t c = s[k], prev = k > a ? s[k - 1] : 0, next = k + 1 < b ? s[k + 1] : 0;
        bool atEnd = k + 1 == b && k > a && !(b < s.size() && isApostrophe(s[b]));
        switch (script) {
        case Script::Greek:
            if ((c == 0x3C2 && letterScript(next) == Script::Greek) || (c == 0x3C3 && atEnd)) v++;
            break;
        case Script::Hebrew: {
            bool final = c == 0x5DA || c == 0x5DD || c == 0x5DF || c == 0x5E3 || c == 0x5E5;
            bool medial = c == 0x5DB || c == 0x5DE || c == 0x5E0 || c == 0x5E4 || c == 0x5E6;
            if ((final && letterScript(next) == Script::Hebrew) || (medial && atEnd)) v++;
            break;
        }
        case Script::Thai: {
            auto consonant = [](char32_t x) { return x >= 0xE01 && x <= 0xE2E; };
            if (isThaiMark(c) && !consonant(prev) && !isThaiMark(prev)) v++;
            else if ((c == 0xE30 || c == 0xE32 || c == 0xE33 || c == 0xE45) && !consonant(prev) && !isThaiMark(prev) &&
                     !(c == 0xE30 && prev == 0xE32))
                v++;
            else if (c >= 0xE40 && c <= 0xE44 && !consonant(next)) v++;
            break;
        }
        default:
            break;
        }
    }
    return v;
}

TextStats analyze(const std::u32string &s, const CodePage &page) {
    TextStats st;
    st.languageHits.assign(page.languages.size(), 0);
    for (size_t i = 0; i < s.size();) {
        char32_t c = s[i];
        if ((c >= 0x80 && c <= 0x9F) || (c >= 0xE000 && c <= 0xF8FF) || c == 0xFFFD) {
            st.invalid = true;
            return st;
        }
        if (!isWordChar(c)) {
            if (c >= 0x80) {
                bool inside = i > 0 && i + 1 < s.size() && isWordChar(s[i - 1]) && isWordChar(s[i + 1]);
                if (inside ? !joinsWords(c) : !isCommonSymbol(c)) st.odd++;
            }
            i++;
            continue;
        }
        size_t a = i, b = i;
        while (b < s.size() && isWordChar(s[b])) b++;
        i = b;
        st.words++;
        bool ascii = false;
        int letters = 0, upper = 0, nonAscii = 0;
        bool firstUpper = false;
        for (size_t k = a; k < b; k++) {
            if (isMark(s[k])) continue;
            bool up = lowerOf(s[k]) != s[k];
            if (letters == 0) firstUpper = up;
            letters++;
            upper += up;
            if (isAsciiLetter(s[k])) ascii = true;
        }
        bool oneCase = upper == 0 || upper == letters || (upper == 1 && firstUpper);
        for (size_t k = a; k < b; k++) {
            char32_t ch = s[k];
            if (ch < 0x80 || isMark(ch)) continue;
            nonAscii++;
            st.letters++;
            if (ascii) st.mixed++;
            if (letterScript(ch) != page.script) continue;
            st.inScript++;
            st.caseOk += oneCase;
            char32_t lc = lowerOf(ch);
            if (page.frequent.find(lc) != std::u32string_view::npos) st.frequent++;
            for (size_t l = 0; l < page.languages.size(); l++) st.languageHits[l] += page.languages[l].has(lc);
        }
        if (nonAscii) st.foreignWords++;
        if (nonAscii >= 2)
            for (size_t k = a; k < b; k++) st.inLongWords += s[k] >= 0x80 && letterScript(s[k]) == page.script;
        st.violations += spellingViolations(s, a, b, page.script);
    }
    return st;
}

/// 0 (not this code page) ... 1 (looks right).
double plausibility(const TextStats &st, const CodePage &page) {
    if (st.invalid) return 0;
    double oddShare = double(st.odd) / double(std::max(1, st.letters + st.odd));
    double clean = std::max(0.0, 1 - 3 * oddShare);
    if (page.script == Script::Latin) {
        // Accented letters stand among ASCII letters, and all belong to one language of the code page.
        if (st.letters == 0) return 0.5 * clean;
        int bestLanguage = 0;
        for (int h : st.languageHits) bestLanguage = std::max(bestLanguage, h);
        double mixed = double(st.mixed) / st.letters;
        return double(bestLanguage) / st.letters * std::min(1.0, mixed / 0.5) * clean;
    }
    if (st.letters == 0 || st.inScript == 0) return 0;
    double score = double(st.inScript) / st.letters;                              // one script
    score *= std::max(0.0, 1 - 2 * double(st.mixed) / st.letters);                // not inside Latin words
    score *= std::min(1.0, 10 * double(st.foreignWords) / std::max(1, st.words)); // more than a stray letter
    score *= std::min(1.0, 2 * double(st.inLongWords) / st.inScript);             // real words
    score *= std::max(0.0, 1 - 10 * double(st.violations) / st.inScript);         // spelling
    if (page.script == Script::Cyrillic || page.script == Script::Greek) {
        score *= double(st.caseOk) / st.inScript;
        double needed = page.script == Script::Cyrillic ? 0.5 : 0.6;
        score *= std::min(1.0, double(st.frequent) / st.inScript / needed);
    }
    return score * clean;
}

const std::vector<CodePage> &singleByteCodePages() {
    // Ties go to the earlier code page (identical text in practice, e.g. German in 1250 / 1252).
    static const std::vector<CodePage> pages = {
        {"windows-1251", Script::Cyrillic, {}, U"оеаинтсрвлі"},
        {"KOI8-R", Script::Cyrillic, {}, U"оеаинтсрвлі"},
        {"windows-1253", Script::Greek, {}, U"αοειτνσςηρπκμλυάέίόήύώ"},
        {"windows-1255", Script::Hebrew, {}, {}},
        {"windows-1256", Script::Arabic, {}, {}},
        {"CP874", Script::Thai, {}, {}},
        {"windows-1252",
         Script::Latin,
         {{U"àâæçéèêëîïôœùûüÿ"},  // French
          {U"äöüß"},              // German
          {U"áéíóúñü"},           // Spanish
          {U"áâãàçéêíóôõú"},      // Portuguese
          {U"àèéìíîòóùú"},        // Italian
          {U"àçéèíïòóúü"},        // Catalan
          {U"áéëíïóöúüè"},        // Dutch
          {U"æøåéóôèü"},          // Danish, Norwegian
          {U"åäöéšž"},            // Swedish, Finnish
          {U"áéíóúýþæöð"}},       // Icelandic
         {}},
        {"windows-1250",
         Script::Latin,
         {{U"ąćęłńóśźż"},         // Polish
          {U"áčďéěíňóřšťúůýž"},   // Czech
          {U"áäčďéíĺľňóôŕšťúýž"}, // Slovak
          {U"áéíóöőúüű"},         // Hungarian
          {U"čćđšž"},             // Croatian, Bosnian, Serbian, Slovenian
          {U"ăâîşţ"},             // Romanian
          {U"çë"},                // Albanian
          {U"äöüß"}},             // German
         {}},
        {"windows-1254", Script::Latin, {{U"çğıöşüâîû"}}, {}}, // Turkish
        {"windows-1257",
         Script::Latin,
         {{U"ąčęėįšųūž"},   // Lithuanian
          {U"āčēģīķļņšūž"}, // Latvian
          {U"äöõüšž"}},     // Estonian
         {}},
        {"windows-1258", Script::Latin, {{U"àáâãèéêìíòóôõùúýăđĩũơư", true}}, {}}, // Vietnamese
    };
    return pages;
}

} // namespace

std::optional<std::string> SubtitleSource::decodeText(const std::string &data) {
    if (startsWith(data, "\xEF\xBB\xBF")) return std::nullopt;
    if (startsWith(data, "\xFF\xFE") || startsWith(data, "\xFE\xFF")) {
        if (auto s = convertToUtf8(data, "UTF-16")) return s;
    }
    // Before the UTF-8 test (UTF-16 Latin or Cyrillic text is often valid UTF-8 byte by byte) and the
    // CJK code pages (which can accept UTF-16 bytes too).
    if (auto s = bomlessUtf16(data)) return s;
    if (isValidUtf8(data)) return std::nullopt;

    struct Candidate {
        const char *charset;
        CjkLanguage language;
    };
    // Double-byte code pages, the user's language first (e.g. CP949 .smi files for Korean users). A CJK
    // decoding must also look like that language: random Latin-1 text sometimes decodes without error.
    const Candidate korean[] = {{"CP949", CjkLanguage::Korean}, {"EUC-KR", CjkLanguage::Korean}};
    const Candidate japaneseC[] = {{"SHIFT_JIS", CjkLanguage::Japanese}, {"EUC-JP", CjkLanguage::Japanese}};
    const Candidate chineseC[] = {{"GB18030", CjkLanguage::Chinese}, {"BIG5", CjkLanguage::Chinese}};
    std::vector<Candidate> list;
    std::string lang = userLanguage();
    if (lang == "ko") list.insert(list.end(), std::begin(korean), std::end(korean));
    else if (lang == "ja") list.insert(list.end(), std::begin(japaneseC), std::end(japaneseC));
    else if (lang == "zh") list.insert(list.end(), std::begin(chineseC), std::end(chineseC));
    list.push_back(korean[0]);
    list.push_back(japaneseC[0]);
    list.push_back(chineseC[0]);
    list.push_back(chineseC[1]);
    list.push_back(japaneseC[1]);
    for (const Candidate &c : list) {
        auto s = convertToUtf8(data, c.charset);
        if (s && readsAs(c.language, data, codePoints(*s))) return s;
    }

    // Single-byte code pages: the most plausible decoding.
    double bestScore = 0.5;
    std::optional<std::string> best;
    for (const CodePage &page : singleByteCodePages()) {
        auto s = convertToUtf8(data, page.charset);
        if (!s) continue;
        double score = plausibility(analyze(codePoints(*s), page), page);
        if (score > bestScore) {
            bestScore = score;
            best = std::move(s);
        }
    }
    if (best) return best;
    if (auto s = convertToUtf8(data, "windows-1252")) return s;
    return convertToUtf8(data, "latin1");
}

std::shared_ptr<SubtitleSource> SubtitleSource::load(const std::string &url) {
    std::string path = url;
    std::string ext = fileExtension(url);
    // VobSub: the .idx describes the .sub next to it.
    if (ext == "sub") {
        std::string idx = pathString(u8path(url).replace_extension(".idx"));
        if (fileExists(idx)) path = idx;
    }
    fs::path tempDir;
    if (fileExtension(path) != "idx" && isTextExtension(ext)) {
        std::ifstream in(u8path(url), std::ios::binary);
        if (in) {
            std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            if (auto text = decodeText(data)) {
                // FFmpeg expects UTF-8: convert (e.g. CP949 .smi files) into a temporary copy.
                std::error_code ec;
                tempDir = fs::temp_directory_path(ec) / u8path("TPlayer-" + randomHex(8));
                if (!ec && fs::create_directories(tempDir, ec)) {
                    fs::path p = tempDir / u8path(fileName(url));
                    std::ofstream out(p, std::ios::binary);
                    out.write(text->data(), std::streamsize(text->size()));
                    if (out) path = pathString(p);
                }
            }
        }
    }
    char err[256] = {0};
    VDSubSource *h = vd_sub_source_open(path.c_str(), err, sizeof err);
    if (!tempDir.empty()) {
        std::error_code ec;
        fs::remove_all(tempDir, ec);
    }
    if (!h) throw SubtitleError(std::string("Cannot load subtitles: ") + err);
    return std::make_shared<SubtitleSource>(h, url);
}

std::vector<std::string> SubtitleSource::matchingFiles(const std::string &videoPath) {
    std::string base = toLower(fileStem(videoPath));
    fs::path dir = u8path(videoPath).parent_path();
    if (dir.empty()) dir = ".";
    std::error_code ec;
    std::vector<fs::directory_entry> siblings;
    for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        siblings.push_back(*it);
    // Videos as the player knows them (rmvb, vob… too): otherwise each episode of such a season looks
    // alone in its folder and takes every file in Subs/.
    int videos = 0;
    for (const auto &s : siblings) {
        std::error_code e2;
        if (s.is_regular_file(e2) && isVideoFile(pathString(s.path()))) videos++;
    }
    bool aloneInFolder = videos <= 1;

    // (folder, accept files whatever their name)
    std::vector<std::pair<fs::path, bool>> dirs = {{dir, false}};
    for (const auto &d : siblings) {
        std::error_code e2;
        if (!d.is_directory(e2)) continue;
        std::string n = toLower(pathString(d.path().filename()));
        if (n != "sub" && n != "subs" && n != "subtitle" && n != "subtitles") continue;
        dirs.emplace_back(d.path(), aloneInFolder);
        for (auto it = fs::directory_iterator(d.path(), e2); !e2 && it != fs::directory_iterator(); it.increment(e2)) {
            std::error_code e3;
            if (it->is_directory(e3) && toLower(pathString(it->path().filename())) == base) dirs.emplace_back(it->path(), true);
        }
    }
    std::vector<std::string> found;
    std::string self = canonicalPath(videoPath);
    for (auto &[d, any] : dirs) {
        std::error_code e2;
        for (auto it = fs::directory_iterator(d, e2); !e2 && it != fs::directory_iterator(); it.increment(e2)) {
            std::error_code e3;
            if (!it->is_regular_file(e3)) continue;
            std::string f = pathString(it->path());
            std::string ext = fileExtension(f);
            if (!isSubtitleFile(f) || ext == "txt") continue;
            if (canonicalPath(f) == self) continue;
            if (!any && !startsWith(toLower(fileStem(f)), base)) continue;
            // .idx + .sub pairs: load once (through the .sub).
            if (ext == "idx" && fileExists(pathString(fs::path(it->path()).replace_extension(".sub")))) continue;
            found.push_back(f);
        }
    }
    std::sort(found.begin(), found.end(),
              [](const std::string &a, const std::string &b) { return naturalCompare(fileName(a), fileName(b)) < 0; });
    return found;
}

double SubtitleSource::timeOrigin(const VideoSource &video) const {
    if (file.empty()) return 0;
    return video.info.containerStartTime ? *video.info.containerStartTime : video.index->ptsSeconds(0);
}

SubtitleTrack::SubtitleTrack(std::shared_ptr<SubtitleSource> src, const SubtitleStream &st, int vw, int vh)
    : source(std::move(src)), stream(st) {
    char err[256] = {0};
    handle_ = vd_sub_track_create(source->handle, st.position, vw, vh, err, sizeof err);
    if (!handle_) throw SubtitleError(std::string("Cannot load subtitles: ") + err);
    eventCount = vd_sub_track_event_count(handle_);
}

SubtitleTrack::~SubtitleTrack() { vd_sub_track_free(handle_); }

SubtitleTrack::Rendered SubtitleTrack::render(int64_t t, int width, int height, double fontScale) {
    VDSubImage img{};
    uint8_t *px = nullptr;
    vd_sub_render(handle_, t, width, height, fontScale, &img, &px);
    Rendered r;
    if (!img.changed) {
        vd_free(px);
        return r;
    }
    if (!px || img.w <= 0 || img.h <= 0) {
        vd_free(px);
        r.kind = Rendered::Empty;
        return r;
    }
    r.kind = Rendered::Image;
    r.x = img.x;
    r.y = img.y;
    r.w = img.w;
    r.h = img.h;
    r.pixels = std::shared_ptr<uint8_t>(px, [](uint8_t *p) { vd_free(p); });
    return r;
}

void SubtitleTrack::invalidate() { vd_sub_track_invalidate(handle_); }

std::optional<SubtitleTrack::Cue> SubtitleTrack::cue(int64_t t) const {
    int64_t s = 0, e = 0;
    char buf[1024] = {0};
    int n = vd_sub_cues_at(handle_, t, &s, &e, buf, sizeof buf);
    if (n <= 0) return std::nullopt;
    return Cue{s, e, buf, n};
}

std::optional<int64_t> SubtitleTrack::step(int64_t t, int direction) const {
    int64_t out = 0;
    if (vd_sub_step(handle_, t, direction, &out)) return out;
    return std::nullopt;
}

} // namespace tp
