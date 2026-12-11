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
// Carried forward from runtime/xdk/d3d8.cpp.
#pragma once

#include "../../runtime/frame_pause.h"
#include "../../runtime/native_refresh_deadline.h"

#include <algorithm>
#include <cstdint>
#include <new>
#include <stop_token>

namespace xdk {

template<bool Older, class Write>
void InitializeVerticalBlankEvent(uint32_t device, uint32_t event, Write&& write) {
    write(event, 0x00040000);
    write(event + 4, 1);
    if constexpr (Older) {
        const uint32_t links = device + event + 8;
        write(event + 8, links);
        write(event + 12, links);
    }
}

// The host supplies guest execution, backing and kernel event services.
// The source field completes before the notification and original callback.
template<bool Older, class Host>
void RunNativeVerticalBlank(std::stop_token stop, Host& host) {
    using clock = NativeRefreshDeadline::Clock;
    if (stop.stop_requested()) return;
    struct CallbackStorage {
        Host& host;
        uint32_t address = 0;
        ~CallbackStorage() { if (address) host.FreeCallbackInfo(address); }
    } info{host};
    if constexpr (!Older) {
        info.address = host.AllocateCallbackInfo();
        if (!info.address) throw std::bad_alloc();
    }

    uint32_t shown = 0;
    bool native_field = false;
    NativeRefreshDeadline refresh_deadline(stop);
    auto next = clock::now();
    while (!stop.stop_requested()) {
        if (temp_recomp::FramePause::Held()) {
            // paused for a capture: no blanks count while the title stands still
            temp_recomp::FramePause::WaitWhileHeld([&] { return stop.stop_requested(); });
            if (stop.stop_requested()) return;
            next = clock::now();
        }
        std::chrono::nanoseconds period = std::chrono::microseconds(16667);
        if constexpr (requires { host.Period(); }) period = host.Period();
        next = (std::max)(next + period, clock::now());
        if constexpr (requires { host.Correction(next); }) next += host.Correction(next);
        if (!refresh_deadline.WaitUntil(next) || stop.stop_requested()) return;
        if constexpr (requires { host.Blank(next); }) host.Blank(next);
        [[maybe_unused]] const auto executing = host.EnterGuestExecution();
        const uint32_t count = host.ReadCount() + 1;
        const uint32_t swaps = host.ReadSwaps();
        host.WriteCount(count);
        if constexpr (Older) {
            native_field = !native_field;
            host.PublishField(native_field);
        }
        auto event = host.Event();
        host.Signal(event);
        const auto callback = host.ReadCallback();
        if (callback) {
            [[maybe_unused]] const auto scope = host.EnterCallback();
            if constexpr (Older) {
                host.Call(callback, count);
            } else {
                host.WriteCallbackInfo(info.address, count, swaps, swaps != shown);
                host.Call(callback, info.address);
            }
        }
        if (stop.stop_requested()) return;
        shown = swaps;
        host.WaitBeforeReset();
        if (!stop.stop_requested()) host.Reset(event);
    }
}

} // namespace xdk

