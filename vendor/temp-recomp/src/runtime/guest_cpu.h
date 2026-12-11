// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// One guest processor for all guest threads.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <vector>

#include "guest_cpu_gate.h"

namespace temp_recomp {

// The Xbox has one processor and always runs the ready thread with the highest
// priority. Some middleware relies on that: CRI's ADX locks by raising the
// caller above every other thread, which excludes nothing when guest threads
// run in parallel. Titles with such a lock get this scheduler; others keep
// running in parallel.
//
// A guest thread needs the processor to run guest code. It gives it up when it
// sleeps in the host, when it returns from a host call while a better thread
// waits, or inside guest code, where the waiting thread stops it. A thread is
// never stopped inside host code, which can hold host locks. Threads that are
// not workers (vertical blank, audio and timer callbacks) are the Xbox's
// interrupts and run at once.
class GuestCpu {
public:
    using Clock = std::chrono::steady_clock;
    // Whether the instruction at this host address belongs to recompiled code.
    using InGuestCode = bool (*)(uint64_t) noexcept;
    static constexpr auto kQuantum = std::chrono::milliseconds(20);
    static constexpr int kNormalPriority = 8;

    // Before the first guest thread. The scheduler lives as long as the process.
    static void Enable(InGuestCode in_guest_code);
    // With the host addresses of the recompiled functions in this executable.
    static void Enable(std::vector<uint64_t> functions);
    static bool Enabled() noexcept { return GuestCpuGate::Active() != nullptr; }

    // The calling thread becomes a worker and waits for its turn. `owner`
    // names it below. The two numbers are the thread's own, 1 to 15 and above
    // 0 while NtSuspendThread holds it; other threads may have changed them
    // before it got here.
    static void Join(const void* owner, const std::atomic<int>& priority, const std::atomic<int>& suspend_count);
    static void Leave() noexcept;

    // After a change to either number.
    static void Refresh(const void* owner) noexcept;
    // The caller lets ready threads of its own priority run first.
    static void YieldTurn() noexcept;
    // Shutdown: every thread runs, so each can reach its next wait and end.
    static void Abandon() noexcept;

    // Xbox priority for KeSetBasePriorityThread's increment; 16 and above saturate.
    static int BasePriority(int increment) noexcept {
        if (increment >= 16) return 15;
        if (increment <= -16) return 1;
        const int priority = kNormalPriority + increment;
        return priority < 1 ? 1 : priority > 15 ? 15 : priority;
    }
};

}  // namespace temp_recomp
