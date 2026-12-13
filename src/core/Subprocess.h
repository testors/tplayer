#pragma once
// Runs a command line tool with its standard output and error captured (used for ffmpeg).

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace tp {

class Process {
public:
    Process();
    ~Process();
    Process(const Process &) = delete;
    Process &operator=(const Process &) = delete;

    /// Called on reader threads with chunks of output, until the pipe closes.
    std::function<void(const char *data, size_t size)> onStdout, onStderr;

    /// Starts `program` (a path) with `args` (UTF-8); standard input is the null device.
    bool start(const std::string &program, const std::vector<std::string> &args, std::string *error);
    /// Waits for the process to end and for its output to be delivered. Returns the exit code, or -1
    /// when it was killed / crashed.
    int wait();
    /// Asks the process to stop (and kills it if it does not within a moment).
    void terminate();
    bool started() const { return started_; }

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
    bool started_ = false;
    std::vector<std::thread> readers_;
};

} // namespace tp
