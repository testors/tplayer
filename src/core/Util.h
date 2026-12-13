#pragma once
// Small portable helpers for the UI-free core: UTF-8 paths, text, charsets and the platform.
// Strings are UTF-8 everywhere (also file paths on Windows).

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace tp {

namespace fs = std::filesystem;

/// UTF-8 string <-> filesystem path (wide on Windows).
fs::path u8path(const std::string &utf8);
std::string pathString(const fs::path &p);

std::string toLower(std::string s);
bool startsWith(const std::string &s, const std::string &prefix);
bool endsWith(const std::string &s, const std::string &suffix);
std::string trim(const std::string &s);
std::vector<std::string> split(const std::string &s, char sep, bool skipEmpty = false);
std::string join(const std::vector<std::string> &v, const std::string &sep);
/// printf-style formatting into a std::string.
std::string format(const char *fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

/// File name of a path ("movie.mkv"), its extension without the dot, lower case ("mkv"), and the
/// name without the extension ("movie").
std::string fileName(const std::string &path);
std::string fileExtension(const std::string &path);
std::string fileStem(const std::string &path);
std::string parentDirectory(const std::string &path);
bool fileExists(const std::string &path);
bool isDirectory(const std::string &path);
std::string absolutePath(const std::string &path);
/// Canonical path (symlinks resolved) or the absolute path when it does not exist.
std::string canonicalPath(const std::string &path);

/// Finder-like ordering: case-insensitive, digit runs compared by value ("ep2" < "ep10").
int naturalCompare(const std::string &a, const std::string &b);

/// Converts text in `charset` (e.g. "CP949", "Shift_JIS", "windows-1251", "KOI8-R", "CP874", "UTF-16",
/// "UTF-16LE") to UTF-8. nullopt when the bytes are not valid in that charset or it is not available.
std::optional<std::string> convertToUtf8(const std::string &bytes, const char *charset);
bool isValidUtf8(const std::string &s);

/// The user's interface language as an ISO 639-1 code ("ko"). Set by the app from its locale; the
/// default comes from the environment.
std::string userLanguage();
void setUserLanguage(const std::string &code);

/// Directory of the running executable.
std::string executableDirectory();
bool isExecutableFile(const std::string &path);
/// Looks a program up on PATH (adds .exe on Windows). Empty when not found.
std::string findExecutable(const std::string &name);

/// A macOS package (an .app, .photoslibrary, ... shown as a file by the Finder).
bool isPackageDirectory(const std::string &path);
/// Dot files and (Windows) files with the hidden attribute.
bool isHiddenFile(const std::string &path);

int64_t physicalMemoryMB();
std::string randomHex(int bytes);

/// Monotonic clock in seconds.
double monotonicSeconds();

} // namespace tp
