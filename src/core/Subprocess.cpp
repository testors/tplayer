#include "Subprocess.h"

#include "Util.h"

#include <atomic>
#include <chrono>
#include <mutex>

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace tp {

/// Held while a child is being started: the pipe ends a child writes to are inheritable for that
/// moment, and a child started at the same time by another thread (two encode windows) would keep
/// them open, so the first job would never see the end of its output.
static std::mutex &spawnMutex() {
    static std::mutex m;
    return m;
}

#if defined(_WIN32)

struct Process::Impl {
    PROCESS_INFORMATION pi{};
    HANDLE outRead = nullptr, errRead = nullptr;
    std::atomic<bool> done{false}; // set by wait(), read by terminate() on another thread
    int exitCode = -1;
    std::mutex m;
};

static std::wstring widen(const std::string &s) { return u8path(s).wstring(); }

/// Quotes one argument for CreateProcess / the MSVC runtime's command line parser.
static std::wstring quoteArg(const std::wstring &a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    for (size_t i = 0;; i++) {
        size_t backslashes = 0;
        while (i < a.size() && a[i] == L'\\') {
            i++;
            backslashes++;
        }
        if (i == a.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        }
        if (a[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out += L'"';
        } else {
            out.append(backslashes, L'\\');
            out += a[i];
        }
    }
    out += L'"';
    return out;
}

Process::Process() : d_(std::make_unique<Impl>()) {}

Process::~Process() {
    if (started_ && !d_->done) {
        terminate();
        wait();
    }
    for (auto &t : readers_)
        if (t.joinable()) t.join();
    if (d_->pi.hProcess) CloseHandle(d_->pi.hProcess);
    if (d_->pi.hThread) CloseHandle(d_->pi.hThread);
}

bool Process::start(const std::string &program, const std::vector<std::string> &args, std::string *error) {
    std::lock_guard<std::mutex> spawning(spawnMutex());
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE outWrite = nullptr, errWrite = nullptr;
    if (!CreatePipe(&d_->outRead, &outWrite, &sa, 0) || !CreatePipe(&d_->errRead, &errWrite, &sa, 0)) {
        if (error) *error = "cannot create pipes";
        return false;
    }
    SetHandleInformation(d_->outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(d_->errRead, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    std::wstring cmd = quoteArg(widen(program));
    for (const auto &a : args) cmd += L" " + quoteArg(widen(a));
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul;
    si.StartupInfo.hStdOutput = outWrite;
    si.StartupInfo.hStdError = errWrite;
    // The child inherits these handles only, not any other inheritable handle of this process.
    HANDLE inherit[3];
    DWORD inheritCount = 0;
    if (nul != INVALID_HANDLE_VALUE) inherit[inheritCount++] = nul;
    inherit[inheritCount++] = outWrite;
    inherit[inheritCount++] = errWrite;
    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<char> attrBuf(attrSize);
    auto *attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    bool attrsMade = attrSize > 0 && InitializeProcThreadAttributeList(attrs, 1, 0, &attrSize);
    bool listed = attrsMade && UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit,
                                                         inheritCount * sizeof(HANDLE), nullptr, nullptr);
    DWORD flags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
    if (listed) {
        si.lpAttributeList = attrs;
        flags |= EXTENDED_STARTUPINFO_PRESENT;
    }
    std::wstring prog = widen(program);
    BOOL ok = CreateProcessW(prog.c_str(), cmd.data(), nullptr, nullptr, TRUE, flags, nullptr, nullptr, &si.StartupInfo,
                             &d_->pi);
    DWORD createError = ok ? 0 : GetLastError();
    if (attrsMade) DeleteProcThreadAttributeList(attrs);
    CloseHandle(outWrite);
    CloseHandle(errWrite);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!ok) {
        if (error) *error = format("cannot run %s (error %lu)", program.c_str(), createError);
        CloseHandle(d_->outRead);
        CloseHandle(d_->errRead);
        return false;
    }
    started_ = true;
    auto reader = [](HANDLE h, std::function<void(const char *, size_t)> *cb) {
        char buf[8192];
        DWORD n = 0;
        while (ReadFile(h, buf, sizeof buf, &n, nullptr) && n > 0)
            if (*cb) (*cb)(buf, n);
        CloseHandle(h);
    };
    readers_.emplace_back(reader, d_->outRead, &onStdout);
    readers_.emplace_back(reader, d_->errRead, &onStderr);
    return true;
}

int Process::wait() {
    if (!started_) return -1;
    if (!d_->done) {
        WaitForSingleObject(d_->pi.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(d_->pi.hProcess, &code);
        d_->exitCode = int(code);
        d_->done = true;
    }
    for (auto &t : readers_)
        if (t.joinable()) t.join();
    return d_->exitCode;
}

void Process::terminate() {
    if (started_ && !d_->done) TerminateProcess(d_->pi.hProcess, 1);
}

#else

struct Process::Impl {
    pid_t pid = -1;
    std::atomic<bool> done{false}; // set by wait(), read by terminate() on another thread
    int exitCode = -1;
    std::mutex m;
    /// Shared with the SIGKILL watcher: set (under its lock) before the child is reaped, so the
    /// watcher never signals a PID that may already belong to another process.
    struct Reap {
        std::mutex m;
        bool reaped = false;
    };
    std::shared_ptr<Reap> reap = std::make_shared<Reap>();
};

Process::Process() : d_(std::make_unique<Impl>()) {}

Process::~Process() {
    if (started_ && !d_->done) {
        terminate();
        wait();
    }
    for (auto &t : readers_)
        if (t.joinable()) t.join();
}

/// A pipe whose ends are both close-on-exec (the child gets its end through dup2, which clears the
/// flag on the copy) and above the standard descriptors, so dup2 onto 1 or 2 always makes a copy.
static bool makePipe(int fds[2]) {
    if (pipe(fds) != 0) return false;
    for (int i = 0; i < 2; i++) {
        if (fds[i] <= 2) {
            int moved = fcntl(fds[i], F_DUPFD_CLOEXEC, 3);
            if (moved < 0) {
                close(fds[0]);
                close(fds[1]);
                return false;
            }
            close(fds[i]);
            fds[i] = moved;
        } else {
            fcntl(fds[i], F_SETFD, FD_CLOEXEC);
        }
    }
    return true;
}

bool Process::start(const std::string &program, const std::vector<std::string> &args, std::string *error) {
    std::lock_guard<std::mutex> spawning(spawnMutex());
    int out[2], err[2];
    if (!makePipe(out)) {
        if (error) *error = "cannot create pipes";
        return false;
    }
    if (!makePipe(err)) {
        close(out[0]);
        close(out[1]);
        if (error) *error = "cannot create pipes";
        return false;
    }
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_adddup2(&fa, err[1], 2);
    std::vector<char *> argv;
    argv.push_back(const_cast<char *>(program.c_str()));
    for (const auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = -1;
    int r = posix_spawn(&pid, program.c_str(), &fa, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&fa);
    close(out[1]);
    close(err[1]);
    if (r != 0) {
        close(out[0]);
        close(err[0]);
        if (error) *error = format("cannot run %s: %s", program.c_str(), strerror(r));
        return false;
    }
    d_->pid = pid;
    started_ = true;
    auto reader = [](int fd, std::function<void(const char *, size_t)> *cb) {
        char buf[8192];
        for (;;) {
            ssize_t n = read(fd, buf, sizeof buf);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            if (*cb) (*cb)(buf, size_t(n));
        }
        close(fd);
    };
    readers_.emplace_back(reader, out[0], &onStdout);
    readers_.emplace_back(reader, err[0], &onStderr);
    return true;
}

int Process::wait() {
    if (!started_) return -1;
    if (!d_->done) {
        // Wait for the exit without reaping, mark it reaped for the watcher, then reap.
        siginfo_t si{};
        while (waitid(P_PID, id_t(d_->pid), &si, WEXITED | WNOWAIT) < 0 && errno == EINTR) {
        }
        {
            std::lock_guard<std::mutex> g(d_->reap->m);
            d_->reap->reaped = true;
        }
        int status = 0;
        while (waitpid(d_->pid, &status, 0) < 0 && errno == EINTR) {
        }
        d_->exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        d_->done = true;
    }
    for (auto &t : readers_)
        if (t.joinable()) t.join();
    return d_->exitCode;
}

void Process::terminate() {
    if (!started_ || d_->done) return;
    pid_t pid = d_->pid;
    {
        // Not once wait() has reaped it: the PID may belong to another process by then.
        std::lock_guard<std::mutex> g(d_->reap->m);
        if (d_->reap->reaped) return;
        ::kill(pid, SIGTERM);
    }
    // Escalate when it does not stop on its own (checked without reaping: wait() does that).
    std::thread([pid, reap = d_->reap] {
        for (int i = 0; i < 40; i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            std::lock_guard<std::mutex> g(reap->m);
            if (reap->reaped) return;
            siginfo_t si{};
            if (waitid(P_PID, id_t(pid), &si, WEXITED | WNOHANG | WNOWAIT) == 0 && si.si_pid == pid) return;
        }
        std::lock_guard<std::mutex> g(reap->m);
        if (!reap->reaped) ::kill(pid, SIGKILL);
    }).detach();
}

#endif

} // namespace tp
