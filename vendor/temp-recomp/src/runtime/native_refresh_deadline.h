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
// Carried forward from runtime/core/refresh_deadline.h, added in 4a770d5.
#pragma once
#include <chrono>
#include <memory>
#include <stop_token>
#include <system_error>
#include <windows.h>

// One owned high-resolution timer per refresh worker. No spinning, callback
// dispatch or completion fabrication: this only waits for a CPU deadline.
class NativeRefreshDeadline {
    struct Close {
        void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
    };
    using Handle = std::unique_ptr<void, Close>;

    struct WakeOnStop {
        HANDLE event;
        void operator()() const noexcept { SetEvent(event); }
    };

    static HANDLE CreateTimer() {
        const auto timer = CreateWaitableTimerExW(nullptr, nullptr,
            CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_MODIFY_STATE | SYNCHRONIZE);
        if (!timer) throw std::system_error(GetLastError(), std::system_category(), "Create refresh timer");
        return timer;
    }

    static HANDLE CreateStopEvent() {
        const auto event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event) throw std::system_error(GetLastError(), std::system_category(), "Create refresh stop event");
        return event;
    }

    Handle timer_;
    Handle stop_event_;
    std::stop_token stop_;
    // The callback unregisters before either handle is closed.
    std::stop_callback<WakeOnStop> wake_;

public:
    using Clock = std::chrono::steady_clock;
    explicit NativeRefreshDeadline(std::stop_token stop = {})
        : timer_(CreateTimer()),
          stop_event_(stop.stop_possible() ? CreateStopEvent() : nullptr),
          stop_(stop),
          wake_(stop_, WakeOnStop{stop_event_.get()}) {}
    NativeRefreshDeadline(const NativeRefreshDeadline&) = delete;
    NativeRefreshDeadline& operator=(const NativeRefreshDeadline&) = delete;
    // False means the owner stopped before the deadline.
    bool WaitUntil(Clock::time_point deadline) {
        for (;;) {
            if (stop_.stop_requested()) return false;
            const auto now = Clock::now();
            if (now >= deadline) return true;
            using Tick = std::chrono::duration<int64_t, std::ratio<1, 10000000>>;
            LARGE_INTEGER due;
            due.QuadPart = -std::chrono::ceil<Tick>(deadline - now).count();
            if (!SetWaitableTimerEx(timer_.get(), &due, 0, nullptr, nullptr, nullptr, 0))
                throw std::system_error(GetLastError(), std::system_category(), "Set refresh deadline");
            if (stop_event_) {
                const HANDLE signals[]{stop_event_.get(), timer_.get()};
                const auto status = WaitForMultipleObjects(2, signals, FALSE, INFINITE);
                if (status == WAIT_OBJECT_0) return false;
                if (status == WAIT_OBJECT_0 + 1) continue;
            } else if (WaitForSingleObject(timer_.get(), INFINITE) == WAIT_OBJECT_0) {
                continue;
            }
            throw std::system_error(GetLastError(), std::system_category(), "Wait for refresh deadline");
        }
    }
};
