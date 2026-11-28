#pragma once

#include <chrono>
#include <future>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <utility>

namespace temp_recomp {

class ManagedWorkerLifetime {
public:
    // Launch returns the lifetime of an asynchronous worker that checks its
    // token. A requested stop must finish before the next worker is launched.
    template<class Prepare, class Launch>
    bool Start(Prepare&& prepare, Launch&& launch) {
        std::lock_guard lock(mutex_);
        const bool running = finished_.valid() && !stop_.stop_requested();
        if (finished_.valid() && !running) {
            if (finished_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
            finished_.get();
        }
        std::forward<Prepare>(prepare)();
        if (running) return true;
        std::stop_source stop;
        auto finished = std::forward<Launch>(launch)(stop.get_token());
        if (!finished.valid()) throw std::logic_error("Managed worker has no completion handle");
        stop_ = std::move(stop);
        finished_ = std::move(finished);
        return true;
    }

    // Wait on the returned handle outside any lock or callback the worker can
    // still need. The handle is also safe to take from the retiring worker.
    std::shared_future<void> RequestStop() {
        std::lock_guard lock(mutex_);
        stop_.request_stop();
        return finished_;
    }

private:
    std::mutex mutex_;
    std::stop_source stop_{std::nostopstate};
    std::shared_future<void> finished_;
};

}  // namespace temp_recomp
