#pragma once

#include <chrono>
#include <future>
#include <stdexcept>
#include <thread>
#include <utility>

namespace temp_recomp {

// Owns a host service with cooperative cancellation and no guest thread state.
// The lifecycle owner serializes Start and JoinFor. The service may observe
// its stop token and report failures through the completion future.
class NativeHostWorker {
public:
    template<class Entry>
    void Start(Entry&& entry) {
        if (thread_.joinable())
            throw std::logic_error("Native host worker is already running");

        std::packaged_task<void(std::stop_token)> task(std::forward<Entry>(entry));
        auto finished = task.get_future();
        thread_ = std::jthread([task = std::move(task)](std::stop_token stop) mutable {
            task(std::move(stop));
        });
        finished_ = std::move(finished);
    }

    bool JoinFor(std::chrono::milliseconds timeout) {
        if (!thread_.joinable()) return true;
        if (thread_.get_id() == std::this_thread::get_id())
            throw std::logic_error("Native host worker cannot join itself");
        if (finished_.wait_for(timeout) != std::future_status::ready) return false;

        thread_.join();
        finished_.get();
        return true;
    }

private:
    std::future<void> finished_;
    std::jthread thread_;
};

} // namespace temp_recomp
