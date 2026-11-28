#pragma once

#include <chrono>
#include <condition_variable>

namespace temp_recomp {

// The queue and last guest pump are both protected by the caller's lock.
// A title that pumps its queue gets first access to pending callbacks.
template <class Lock, class HasCallbacks>
void WaitForAudioCallbacks(std::condition_variable_any& ready, Lock& lock,
                           const std::chrono::steady_clock::time_point& last_pump,
                           HasCallbacks has_callbacks) {
    constexpr auto fallback_delay = std::chrono::milliseconds(250);
    for (;;) {
        ready.wait(lock, has_callbacks);
        const auto deadline = last_pump + fallback_delay;
        if (std::chrono::steady_clock::now() >= deadline) return;
        ready.wait_until(lock, deadline);
    }
}

} // namespace temp_recomp
