// Native wait for the recognized older Direct3D present throttle.
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>

namespace kernel {

// Wakes threads waiting for a displayed frame. The notifier takes the lock
// after its guest publication, so a waiter that checked the guest words
// under the lock cannot miss it. Notification never stands in for the words.
class PresentedFrameProgress {
public:
    void Notify() noexcept {
        { std::lock_guard lock(mutex_); }
        changed_.notify_all();
    }
    template<class Ready>
    bool WaitFor(Ready&& ready, std::chrono::microseconds limit) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, limit, ready);
    }
private:
    std::mutex mutex_;
    std::condition_variable changed_;
};

inline constexpr auto kPresentedFrameSlice = std::chrono::milliseconds(1);

// Called by the native presentation path after it committed a displayed count.
void NotifyPresentedFrame() noexcept;

// Called before the original delay helper while `submitted - displayed >= limit`.
// Sleeps at most one slice and returns as soon as the device's own counts drop
// below the limit; the original comparison then decides whether to continue.
void WaitForPresentedFrame(const volatile uint32_t* displayed, const volatile uint32_t* submitted,
                           uint32_t limit) noexcept;

} // namespace kernel
