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

#include "../guest_cpu_gate.h"

#if defined(TEMP_RECOMP_GUEST_EXECUTION_TRACKING) && TEMP_RECOMP_GUEST_EXECUTION_TRACKING
#include "../guest_write_quiescence.h"

namespace guest_execution {
inline auto Enter() noexcept {
    return temp_recomp::GuestWriteQuiescence::Execution(temp_recomp::NativeGuestExecutionDomain());
}
class Park {
    const temp_recomp::GuestCpuGate::Sleep cpu_;
    const temp_recomp::GuestWriteQuiescence::ParkWhileWaiting writes_;
};

inline void BeforeThreadExit() noexcept {
    temp_recomp::GuestWriteQuiescence::LeaveTerminatingThread();
}
} // namespace guest_execution
#else
namespace guest_execution {
struct Park {
    const temp_recomp::GuestCpuGate::Sleep cpu;
};
struct Execution {};
inline Execution Enter() noexcept { return {}; }
inline void BeforeThreadExit() noexcept {}
} // namespace guest_execution
#endif
