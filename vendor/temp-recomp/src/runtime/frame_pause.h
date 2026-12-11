// Pausing the title for a frame capture (capture runs only: Esc pauses and resumes, Insert saves a frame).
// While held, the renderer keeps showing the last frame, the vertical blank and the audio mixer wait, every
// steady guest clock stands still, and game code waits at its next call into the runtime, so the title continues
// afterwards without a jump in time. Esc takes hold once the renderer has shown a frame that says PAUSED, so the
// frozen picture carries the label. A capture asked for while paused steps the title until the renderer has
// written it, then holds again on the captured frame.
#pragma once
#include "guest_cpu_gate.h"
#include "guest_time.h"
#include "shutdown_state.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace temp_recomp {

class FramePause {
public:
    // paused, shown and not stepping: the renderer, vertical blank and audio mixer wait
    static bool Held() noexcept { return held_.load(std::memory_order_acquire); }
    // asked for, held or stepping: what the picture and title say
    static bool Paused() noexcept { return paused_now_.load(std::memory_order_acquire); }

    // Esc: ask for a pause, or resume; true when now paused
    static bool Toggle() {
        std::lock_guard lock(mutex_);
        paused_ = !paused_;
        stepping_ = engaged_ = false;
        Publish();
        return paused_;
    }
    // The renderer presented a frame; shown: it carried the PAUSED label (or no label is drawn). An asked-for
    // pause takes hold after the first such frame.
    static void Presented(bool shown) {
        if (!shown || !paused_now_.load(std::memory_order_relaxed) || held_.load(std::memory_order_relaxed)) return;
        std::lock_guard lock(mutex_);
        if (!paused_ || engaged_) return;
        engaged_ = true;
        Publish();
    }
    // a capture asked for while paused: run until EndStep
    static void Step() {
        std::lock_guard lock(mutex_);
        if (!paused_) return;
        stepping_ = true;
        Publish();
    }
    // the renderer wrote a capture: a step ends and the title holds on that frame
    static void EndStep() {
        std::lock_guard lock(mutex_);
        if (!stepping_) return;
        stepping_ = false;
        Publish();
    }
    // closing: nothing may stay held
    static void Release() {
        std::lock_guard lock(mutex_);
        paused_ = stepping_ = engaged_ = false;
        Publish();
    }

    // A call from guest code into the runtime (kernel export or native replacement). While held, one made from
    // game code waits here, so no game thread spins on a clock or sound cursor that stands still (TransWorld Surf
    // polled a DirectSound cursor). One made inside another (game code the runtime runs during a call) passes:
    // the outer call may hold runtime locks.
    class GuestEntry {
    public:
        GuestEntry() {
            if (!depth_ && Held()) [[unlikely]]
                WaitWhileHeld([] { return ShutdownRequested(); });
            ++depth_;
        }
        ~GuestEntry() { --depth_; }
        GuestEntry(const GuestEntry&) = delete;
        GuestEntry& operator=(const GuestEntry&) = delete;

    private:
        const GuestCpuGate::Host host_;  // constructed first, destroyed last
        static inline thread_local unsigned depth_ = 0;
    };

    // Returns once released or once stop() is true; stop is checked at least every 50 ms.
    template<class Stop>
    static void WaitWhileHeld(Stop&& stop) {
        std::unique_lock lock(mutex_);
        while (held_.load(std::memory_order_relaxed) && !stop()) changed_.wait_for(lock, std::chrono::milliseconds(50));
    }

    // Waits up to that long for a release; true while still held.
    static bool HeldAfter(std::chrono::milliseconds time) {
        std::unique_lock lock(mutex_);
        changed_.wait_for(lock, time, [] { return !held_.load(std::memory_order_relaxed); });
        return held_.load(std::memory_order_relaxed);
    }

private:
    static void Publish() {
        paused_now_.store(paused_, std::memory_order_release);
        const bool held = paused_ && engaged_ && !stepping_;
        if (held == held_.load(std::memory_order_relaxed)) return;
        if (held) HostGuestClock::Freeze();
        else HostGuestClock::Thaw();
        held_.store(held, std::memory_order_release);
        changed_.notify_all();
    }

    static inline std::mutex mutex_;
    static inline std::condition_variable changed_;
    static inline bool paused_ = false, stepping_ = false, engaged_ = false;
    static inline std::atomic<bool> held_{false}, paused_now_{false};
};

}  // namespace temp_recomp
