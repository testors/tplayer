#pragma once
// Work on background threads whose results come back to the UI thread.

#include <wx/app.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <thread>

namespace tp {

/// Number of background tasks still running (the app waits for them briefly when it quits).
inline std::atomic<int> &backgroundTasks() {
    static std::atomic<int> n{0};
    return n;
}

/// Runs `f` on a new thread.
inline void runInBackground(std::function<void()> f) {
    backgroundTasks()++;
    std::thread([f = std::move(f)] {
        f();
        backgroundTasks()--;
    }).detach();
}

/// Queues `f` on the UI thread (safe from any thread while the app runs).
inline void postToUI(std::function<void()> f) {
    if (wxTheApp) wxTheApp->CallAfter(std::move(f));
}

inline void waitForBackgroundTasks(double seconds) {
    auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (backgroundTasks().load() > 0 && std::chrono::steady_clock::now() < end)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

/// Calls `f` on the UI thread about every `interval` while running, never queueing more than one call
/// (precise playback clock: toolkit timers are coarse on some systems).
class Ticker {
public:
    ~Ticker() { stop(); }
    void start(std::function<void()> f, std::chrono::microseconds interval) {
        stop();
        running_ = std::make_shared<std::atomic<bool>>(true);
        auto pending = std::make_shared<std::atomic<bool>>(false);
        auto running = running_;
        auto fn = std::make_shared<std::function<void()>>(std::move(f));
        thread_ = std::thread([running, pending, fn, interval] {
            while (running->load()) {
                std::this_thread::sleep_for(interval);
                if (!running->load()) break;
                if (pending->exchange(true)) continue;
                postToUI([running, pending, fn] {
                    pending->store(false);
                    if (running->load()) (*fn)();
                });
            }
        });
    }
    void stop() {
        if (running_) running_->store(false);
        if (thread_.joinable()) thread_.join();
        running_.reset();
    }
    bool isRunning() const { return running_ && running_->load(); }

private:
    std::shared_ptr<std::atomic<bool>> running_;
    std::thread thread_;
};

} // namespace tp
