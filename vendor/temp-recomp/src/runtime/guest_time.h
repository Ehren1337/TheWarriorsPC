// Xbox clock scales and reads carried forward from the modified
// XboxXBERecomp CPU dispatch and kernel timing implementations.
/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#pragma once

#include "deadline.h"

#include <atomic>
#include <chrono>
#include <cstdint>

namespace temp_recomp {

inline constexpr uint64_t kXboxCpuFrequency = 733333333;
inline constexpr uint64_t kXboxPerformanceFrequency = 3375000;
inline constexpr int64_t kXboxSystemTimeEpoch = 116444736000000000;

template<class SteadyClock, class SystemClock>
class GuestClock {
public:
    [[gnu::always_inline]] static uint64_t TimeStampCounter() {
        static const int64_t origin = Now();
        return Scale(uint64_t(Now() - origin), kXboxCpuFrequency);
    }

    [[gnu::always_inline]] static uint64_t PerformanceCounter() {
        static const int64_t origin = Now();
        return Scale(uint64_t(Now() - origin), kXboxPerformanceFrequency);
    }

    [[gnu::always_inline]] static uint64_t InterruptTime() {
        static const int64_t origin = Now();
        return uint64_t((Now() - origin) / 100);
    }

    // Steady guest time in nanoseconds: the host's steady clock less every paused interval. Every steady guest
    // clock (time stamp counter, performance counter, interrupt time, tick count) reads it, so while frozen they
    // all stand still and after a thaw they continue from where they stopped. A sequence count makes a read that
    // overlaps a freeze or thaw try again, so each thread sees the clocks move forward only.
    [[gnu::always_inline]] static int64_t Now() {
        for (;;) {
            const uint32_t sequence = sequence_.load(std::memory_order_acquire);
            const int64_t frozen = frozen_.load(std::memory_order_relaxed);
            const int64_t paused = paused_.load(std::memory_order_relaxed);
            const int64_t host = HostNow();
            std::atomic_thread_fence(std::memory_order_acquire);
            if (!(sequence & 1) && sequence_.load(std::memory_order_relaxed) == sequence) [[likely]]
                return frozen != kRunning ? frozen : host - paused;
        }
    }

    // Callers serialize Freeze and Thaw (FramePause holds its lock). Both step 1 ms ahead, so a read whose host
    // clock sample was taken a moment before the change still lies behind the new value.
    static void Freeze() {
        if (frozen_.load(std::memory_order_relaxed) != kRunning) return;
        Write([] { frozen_.store(HostNow() - paused_.load(std::memory_order_relaxed) + kStep, std::memory_order_relaxed); });
    }
    static void Thaw() {
        const int64_t frozen = frozen_.load(std::memory_order_relaxed);
        if (frozen == kRunning) return;
        Write([frozen] {
            paused_.store(HostNow() - frozen - kStep, std::memory_order_relaxed);
            frozen_.store(kRunning, std::memory_order_relaxed);
        });
    }

    [[gnu::always_inline]] static int64_t SystemTime() {
        return ReadHostTime() + system_time_offset_.load(std::memory_order_relaxed);
    }

    // Validated Xbox times are far inside the signed 64-bit range.
    static int64_t SetSystemTime(int64_t new_time) {
        const int64_t host = ReadHostTime();
        return host + system_time_offset_.exchange(new_time - host, std::memory_order_relaxed);
    }

    [[gnu::always_inline]] static int64_t Deadline(int64_t due_100ns) {
        const int64_t steady_ns = Nanoseconds(SteadyClock::now().time_since_epoch());
        return temp_deadline_from_100ns(steady_ns, due_100ns < 0 ? 0 : SystemTime(), due_100ns);
    }

private:
    static constexpr int64_t kRunning = INT64_MIN, kStep = 1000000;
    static inline std::atomic<int64_t> system_time_offset_{0};
    static inline std::atomic<uint32_t> sequence_{0};
    static inline std::atomic<int64_t> frozen_{kRunning}, paused_{0};

    static int64_t HostNow() { return Nanoseconds(SteadyClock::now().time_since_epoch()); }

    template<class Change>
    static void Write(Change change) {
        sequence_.fetch_add(1, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        change();
        sequence_.fetch_add(1, std::memory_order_release);
    }

    static int64_t ReadHostTime() {
        return Nanoseconds(SystemClock::now().time_since_epoch()) / 100 + kXboxSystemTimeEpoch;
    }

    template<class Duration>
    static int64_t Nanoseconds(Duration duration) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
    }

    static constexpr uint64_t Scale(uint64_t ns, uint64_t frequency) noexcept {
        constexpr uint64_t second = 1000000000;
        return ns / second * frequency + ns % second * frequency / second;
    }
};

using HostGuestClock = GuestClock<std::chrono::steady_clock, std::chrono::system_clock>;

} // namespace temp_recomp
