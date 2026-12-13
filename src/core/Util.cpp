#include "Util.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <random>

#if defined(_WIN32)
#include <windows.h>
#else
#include <iconv.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#include <mach-o/dyld.h>
#include <sys/sysctl.h>
#endif

namespace tp {

// MARK: Paths

fs::path u8path(const std::string &utf8) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t *>(utf8.data()), utf8.size()));
}

std::string pathString(const fs::path &p) {
    std::u8string s = p.u8string();
    return std::string(reinterpret_cast<const char *>(s.data()), s.size());
}

std::string toLower(std::string s) {
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

bool startsWith(const std::string &s, const std::string &p) { return s.size() >= p.size() && s.compare(0, p.size(), p) == 0; }
bool endsWith(const std::string &s, const std::string &p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}

std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
    return s.substr(a, b - a);
}

std::vector<std::string> split(const std::string &s, char sep, bool skipEmpty) {
    std::vector<std::string> out;
    size_t start = 0;
    for (;;) {
        size_t i = s.find(sep, start);
        std::string part = s.substr(start, i == std::string::npos ? std::string::npos : i - start);
        if (!skipEmpty || !part.empty()) out.push_back(part);
        if (i == std::string::npos) break;
        start = i + 1;
    }
    return out;
}

std::string join(const std::vector<std::string> &v, const std::string &sep) {
    std::string out;
    for (size_t i = 0; i < v.size(); i++) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

std::string format(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char buf[512];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::string out;
    if (n < 0) {
        va_end(ap2);
        return out;
    }
    if (size_t(n) < sizeof buf) {
        out.assign(buf, size_t(n));
    } else {
        out.resize(size_t(n) + 1);
        vsnprintf(out.data(), out.size(), fmt, ap2);
        out.resize(size_t(n));
    }
    va_end(ap2);
    return out;
}

std::string fileName(const std::string &path) { return pathString(u8path(path).filename()); }
std::string fileExtension(const std::string &path) {
    std::string e = pathString(u8path(path).extension());
    if (!e.empty() && e[0] == '.') e.erase(0, 1);
    return toLower(e);
}
std::string fileStem(const std::string &path) { return pathString(u8path(path).stem()); }
std::string parentDirectory(const std::string &path) { return pathString(u8path(path).parent_path()); }

bool fileExists(const std::string &path) {
    std::error_code ec;
    return fs::exists(u8path(path), ec);
}

bool isDirectory(const std::string &path) {
    std::error_code ec;
    return fs::is_directory(u8path(path), ec);
}

std::string absolutePath(const std::string &path) {
    std::error_code ec;
    fs::path p = fs::absolute(u8path(path), ec);
    return ec ? path : pathString(p.lexically_normal());
}

std::string canonicalPath(const std::string &path) {
    std::error_code ec;
    fs::path p = fs::canonical(u8path(path), ec);
    return ec ? absolutePath(path) : pathString(p);
}

// MARK: Natural ordering

int naturalCompare(const std::string &a, const std::string &b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        unsigned char ca = static_cast<unsigned char>(a[i]), cb = static_cast<unsigned char>(b[j]);
        if (std::isdigit(ca) && std::isdigit(cb)) {
            size_t i0 = i, j0 = j;
            while (i0 < a.size() && a[i0] == '0') i0++;
            while (j0 < b.size() && b[j0] == '0') j0++;
            size_t i1 = i0, j1 = j0;
            while (i1 < a.size() && std::isdigit(static_cast<unsigned char>(a[i1]))) i1++;
            while (j1 < b.size() && std::isdigit(static_cast<unsigned char>(b[j1]))) j1++;
            size_t la = i1 - i0, lb = j1 - j0;
            if (la != lb) return la < lb ? -1 : 1;
            int c = a.compare(i0, la, b, j0, lb);
            if (c != 0) return c < 0 ? -1 : 1;
            i = i1;
            j = j1;
            continue;
        }
        int la = ca < 128 ? std::tolower(ca) : ca, lb = cb < 128 ? std::tolower(cb) : cb;
        if (la != lb) return la < lb ? -1 : 1;
        i++;
        j++;
    }
    if (i < a.size()) return 1;
    if (j < b.size()) return -1;
    return a.compare(b) < 0 ? -1 : (a == b ? 0 : 1);
}

// MARK: Text encodings

bool isValidUtf8(const std::string &s) {
    const auto *p = reinterpret_cast<const unsigned char *>(s.data());
    size_t n = s.size(), i = 0;
    while (i < n) {
        unsigned char c = p[i];
        int len;
        uint32_t cp;
        if (c < 0x80) {
            i++;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            len = 2;
            cp = c & 0x1F;
        } else if ((c & 0xF0) == 0xE0) {
            len = 3;
            cp = c & 0x0F;
        } else if ((c & 0xF8) == 0xF0) {
            len = 4;
            cp = c & 0x07;
        } else {
            return false;
        }
        if (i + size_t(len) > n) return false;
        for (int k = 1; k < len; k++) {
            if ((p[i + size_t(k)] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (p[i + size_t(k)] & 0x3F);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF)) ||
            (cp >= 0xD800 && cp <= 0xDFFF))
            return false;
        i += size_t(len);
    }
    return true;
}

static void appendUtf8(std::string &out, uint32_t cp) {
    if (cp < 0x80) {
        out += char(cp);
    } else if (cp < 0x800) {
        out += char(0xC0 | (cp >> 6));
        out += char(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += char(0xE0 | (cp >> 12));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    } else {
        out += char(0xF0 | (cp >> 18));
        out += char(0x80 | ((cp >> 12) & 0x3F));
        out += char(0x80 | ((cp >> 6) & 0x3F));
        out += char(0x80 | (cp & 0x3F));
    }
}

static std::optional<std::string> fromUtf16(const std::string &bytes, bool bigEndian) {
    std::string out;
    size_t n = bytes.size() / 2;
    auto unit = [&](size_t k) -> uint32_t {
        auto a = static_cast<unsigned char>(bytes[2 * k]), b = static_cast<unsigned char>(bytes[2 * k + 1]);
        return bigEndian ? (uint32_t(a) << 8 | b) : (uint32_t(b) << 8 | a);
    };
    for (size_t k = 0; k < n; k++) {
        uint32_t u = unit(k);
        if (u >= 0xD800 && u <= 0xDBFF && k + 1 < n) {
            uint32_t l = unit(k + 1);
            if (l >= 0xDC00 && l <= 0xDFFF) {
                appendUtf8(out, 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00));
                k++;
                continue;
            }
        }
        if (u >= 0xD800 && u <= 0xDFFF) return std::nullopt;
        appendUtf8(out, u);
    }
    return out;
}

std::optional<std::string> convertToUtf8(const std::string &bytes, const char *charset) {
    std::string cs = toLower(charset);
    if (cs == "utf-16" || cs == "utf16") {
        if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF)
            return fromUtf16(bytes.substr(2), true);
        if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE)
            return fromUtf16(bytes.substr(2), false);
        return fromUtf16(bytes, false);
    }
    // Here on every platform: MultiByteToWideChar does not take code pages 1200 / 1201.
    if (cs == "utf-16le") return fromUtf16(bytes, false);
    if (cs == "utf-16be") return fromUtf16(bytes, true);
    if (cs == "utf-8" || cs == "utf8") {
        if (!isValidUtf8(bytes)) return std::nullopt;
        return bytes;
    }
    if (cs == "latin1" || cs == "iso-8859-1") {
        std::string out;
        for (char c : bytes) appendUtf8(out, static_cast<unsigned char>(c));
        return out;
    }
#if defined(_WIN32)
    UINT cp = 0;
    if (cs == "cp949") cp = 949;
    else if (cs == "euc-kr") cp = 51949;
    else if (cs == "shift_jis") cp = 932;
    else if (cs == "euc-jp") cp = 20932;
    else if (cs == "gb18030") cp = 54936;
    else if (cs == "big5") cp = 950;
    else if (cs == "koi8-r") cp = 20866;
    else if (cs == "cp874" || cs == "windows-874" || cs == "tis-620") cp = 874;
    else if (startsWith(cs, "windows-125") && cs.size() == 12 && cs[11] >= '0' && cs[11] <= '8')
        cp = UINT(1250 + (cs[11] - '0')); // windows-1250 ... windows-1258
    if (!cp || bytes.empty()) return bytes.empty() ? std::optional<std::string>(std::string()) : std::nullopt;
    int wn = MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), nullptr, 0);
    if (wn <= 0) return std::nullopt;
    std::wstring w(size_t(wn), L'\0');
    MultiByteToWideChar(cp, MB_ERR_INVALID_CHARS, bytes.data(), int(bytes.size()), w.data(), wn);
    int un = WideCharToMultiByte(CP_UTF8, 0, w.data(), wn, nullptr, 0, nullptr, nullptr);
    std::string out(size_t(un), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), wn, out.data(), un, nullptr, nullptr);
    return out;
#else
    // iconv names: macOS (libiconv) and glibc both know CP125x; the Thai code page has several
    // spellings, TIS-620 (no Windows punctuation) is the last resort.
    std::vector<std::string> names = {charset};
    if (startsWith(cs, "windows-")) names = {"CP" + cs.substr(8), charset};
    if (cs == "cp874" || cs == "windows-874") names = {"CP874", "WINDOWS-874", "TIS-620"};
    iconv_t cd = iconv_t(-1);
    for (const std::string &name : names)
        if ((cd = iconv_open("UTF-8", name.c_str())) != iconv_t(-1)) break;
    if (cd == iconv_t(-1)) return std::nullopt;
    std::string out;
    out.resize(bytes.size() * 4 + 16);
    char *in = const_cast<char *>(bytes.data());
    size_t inLeft = bytes.size();
    char *o = out.data();
    size_t outLeft = out.size();
    size_t r = iconv(cd, &in, &inLeft, &o, &outLeft);
    iconv_close(cd);
    if (r == size_t(-1) || inLeft != 0) return std::nullopt;
    out.resize(out.size() - outLeft);
    return out;
#endif
}

// MARK: Platform

static std::string &languageStore() {
    static std::string lang = [] {
        const char *vars[] = {"LC_ALL", "LC_MESSAGES", "LANG"};
        for (const char *v : vars) {
            const char *e = std::getenv(v);
            if (e && *e && std::string(e) != "C" && std::string(e) != "POSIX") return toLower(std::string(e).substr(0, 2));
        }
        return std::string("en");
    }();
    return lang;
}

std::string userLanguage() { return languageStore(); }
void setUserLanguage(const std::string &code) {
    if (!code.empty()) languageStore() = toLower(code.substr(0, std::min<size_t>(code.size(), 2)));
}

std::string executableDirectory() {
#if defined(_WIN32)
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(std::size(buf)));
    return pathString(fs::path(std::wstring(buf, n)).parent_path());
#elif defined(__APPLE__)
    char buf[4096];
    uint32_t size = sizeof buf;
    if (_NSGetExecutablePath(buf, &size) != 0) return ".";
    std::error_code ec;
    fs::path p = fs::canonical(fs::path(buf), ec);
    return ec ? parentDirectory(buf) : pathString(p.parent_path());
#else
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? "." : pathString(p.parent_path());
#endif
}

bool isExecutableFile(const std::string &path) {
#if defined(_WIN32)
    std::error_code ec;
    return fs::is_regular_file(u8path(path), ec);
#else
    struct stat st;
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && ::access(path.c_str(), X_OK) == 0;
#endif
}

std::string findExecutable(const std::string &name) {
#if defined(_WIN32)
    const char sep = ';';
    std::string exe = endsWith(toLower(name), ".exe") ? name : name + ".exe";
    const wchar_t *wp = _wgetenv(L"PATH");
    std::string path = wp ? pathString(fs::path(std::wstring(wp))) : std::string();
#else
    const char sep = ':';
    std::string exe = name;
    const char *e = std::getenv("PATH");
    std::string path = e ? e : "";
#endif
    for (const std::string &dir : split(path, sep, true)) {
        std::string c = pathString(u8path(dir) / u8path(exe));
        if (isExecutableFile(c)) return c;
    }
    return {};
}

bool isPackageDirectory(const std::string &path) {
#if defined(__APPLE__)
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(nullptr, reinterpret_cast<const UInt8 *>(path.c_str()),
                                                           CFIndex(path.size()), true);
    if (!url) return false;
    CFBooleanRef v = nullptr;
    bool pkg = false;
    if (CFURLCopyResourcePropertyForKey(url, kCFURLIsPackageKey, &v, nullptr) && v) {
        pkg = CFBooleanGetValue(v);
        CFRelease(v);
    }
    CFRelease(url);
    return pkg;
#else
    (void)path;
    return false;
#endif
}

bool isHiddenFile(const std::string &path) {
    std::string n = fileName(path);
    if (startsWith(n, ".")) return true;
#if defined(_WIN32)
    DWORD a = GetFileAttributesW(u8path(path).c_str());
    if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_HIDDEN)) return true;
#endif
    return false;
}

int64_t physicalMemoryMB() {
#if defined(_WIN32)
    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    if (GlobalMemoryStatusEx(&m)) return int64_t(m.ullTotalPhys >> 20);
    return 8192;
#elif defined(__APPLE__)
    int64_t mem = 0;
    size_t len = sizeof mem;
    if (sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0) return mem >> 20;
    return 8192;
#else
    long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGE_SIZE);
    if (pages > 0 && size > 0) return (int64_t(pages) * size) >> 20;
    return 8192;
#endif
}

std::string randomHex(int bytes) {
    static std::mt19937_64 rng{std::random_device{}() ^ uint64_t(std::chrono::steady_clock::now().time_since_epoch().count())};
    std::string out;
    for (int i = 0; i < bytes; i++) out += format("%02x", unsigned(rng() & 0xFF));
    return out;
}

double monotonicSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

} // namespace tp
