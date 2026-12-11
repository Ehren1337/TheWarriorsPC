#pragma once

#ifdef _WIN32
#include "../host_frame_pacer.h"

#include <atomic>
#include <mutex>

namespace audio {

class CursorProgress {
    struct Waiter {
        HANDLE event;
        Waiter* next = nullptr;
    };

public:
    using Clock = std::chrono::steady_clock;

    uint64_t Observe() const noexcept { return generation_.load(std::memory_order_acquire); }

    uint64_t Capture() noexcept {
        auto generation = Observe();
        if (!generation && generation_.compare_exchange_strong(generation, 1, std::memory_order_acq_rel))
            return 1;
        return generation;
    }

    // Called under the DirectSound voice lock after applying the cursor change.
    // Capture also holds that lock, so publication can stay dormant until the
    // first recognized movie queries a supported audio buffer.
    void Publish() noexcept {
        if (!generation_.load(std::memory_order_relaxed)) return;
        const std::lock_guard lock(mutex_);
        const auto generation = generation_.load(std::memory_order_relaxed);
        if (generation != UINT64_MAX) generation_.store(generation+1, std::memory_order_release);
        for (auto* waiter = waiters_; waiter; waiter = waiter->next) ::SetEvent(waiter->event);
    }

    class Wait {
    public:
        Wait() = default;
        Wait(const Wait&) = delete;
        Wait& operator=(const Wait&) = delete;

        ~Wait() {
            if (timer_) Timer::Close(timer_);
            if (event_) ::CloseHandle(event_);
        }

        bool Until(CursorProgress& progress, uint64_t generation, Clock::time_point deadline) noexcept {
            if (!timer_ || !event_ || Clock::now() >= deadline || !::ResetEvent(event_)) return false;
            Waiter waiter{event_};
            {
                const std::lock_guard lock(progress.mutex_);
                if (!generation || generation == UINT64_MAX || progress.Observe() != generation) return false;
                waiter.next = progress.waiters_;
                progress.waiters_ = &waiter;
            }

            const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline-Clock::now());
            const auto ticks = remaining.count()/100;
            const bool armed = ticks > 0 && Timer::Arm(timer_, -ticks);
            const HANDLE handles[]{event_, timer_};
            const auto result = armed ? ::WaitForMultipleObjects(2, handles, FALSE, INFINITE) : WAIT_FAILED;
            {
                const std::lock_guard lock(progress.mutex_);
                auto** link = &progress.waiters_;
                while (*link != &waiter) link = &(*link)->next;
                *link = waiter.next;
            }
            if (armed) Timer::Cancel(timer_);
            return result == WAIT_OBJECT_0 || result == WAIT_OBJECT_0+1;
        }

    private:
        using Timer = temp_recomp::Win32FrameTimerApi;
        HANDLE timer_ = Timer::Create();
        HANDLE event_ = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
    };

private:
    std::mutex mutex_;
    std::atomic<uint64_t> generation_{0};
    Waiter* waiters_ = nullptr;
};

inline CursorProgress direct_sound_cursor_progress;

} // namespace audio
#endif
