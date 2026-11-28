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
        static const auto origin = SteadyClock::now();
        return Scale(ElapsedNanoseconds(origin), kXboxCpuFrequency);
    }

    [[gnu::always_inline]] static uint64_t PerformanceCounter() {
        static const auto origin = SteadyClock::now();
        return Scale(ElapsedNanoseconds(origin), kXboxPerformanceFrequency);
    }

    [[gnu::always_inline]] static uint64_t InterruptTime() {
        static const auto origin = SteadyClock::now();
        return uint64_t(ElapsedNanoseconds(origin) / 100);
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
    static inline std::atomic<int64_t> system_time_offset_{0};

    static int64_t ReadHostTime() {
        return Nanoseconds(SystemClock::now().time_since_epoch()) / 100 + kXboxSystemTimeEpoch;
    }

    template<class Duration>
    static int64_t Nanoseconds(Duration duration) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count();
    }

    template<class Point>
    static int64_t ElapsedNanoseconds(Point origin) {
        return Nanoseconds(SteadyClock::now() - origin);
    }

    static constexpr uint64_t Scale(uint64_t ns, uint64_t frequency) noexcept {
        constexpr uint64_t second = 1000000000;
        return ns / second * frequency + ns % second * frequency / second;
    }
};

using HostGuestClock = GuestClock<std::chrono::steady_clock, std::chrono::system_clock>;

} // namespace temp_recomp
