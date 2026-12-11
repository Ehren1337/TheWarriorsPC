// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// Where host code meets guest code, for titles whose threads share one guest processor (guest_cpu.h).
#pragma once
#include <atomic>
#include <mutex>

namespace temp_recomp {

struct GuestCpuGate {
    void (*enter_host)() noexcept;  // a guest thread entered a host function
    void (*leave_host)() noexcept;  // and is about to run guest code again
    void (*block)() noexcept;       // it is about to sleep in the host
    void (*call_guest)() noexcept;  // host code is about to call the guest

    // Null in titles that do not need it.
    static const GuestCpuGate* Active() noexcept { return active_.load(std::memory_order_relaxed); }
    static void Activate(const GuestCpuGate& gate) noexcept { active_.store(&gate, std::memory_order_release); }

    class Host {
    public:
        Host() noexcept { if (auto* gate = Active()) [[unlikely]] gate->enter_host(); }
        ~Host() { if (auto* gate = Active()) [[unlikely]] gate->leave_host(); }
        Host(const Host&) = delete;
        Host& operator=(const Host&) = delete;
    };
    // The processor is taken back when the thread returns to guest code, not
    // here: a sleeper still holds the lock its wake-up needs.
    struct Sleep {
        Sleep() noexcept { if (auto* gate = Active()) [[unlikely]] gate->block(); }
    };

private:
    static inline constinit std::atomic<const GuestCpuGate*> active_{nullptr};
};

// A recursive mutex for runtime state that guest threads take inside host calls (the graphics lock). A thread that
// has to wait for it gives up the guest processor first: the holder may be parked in a GPU or display wait and need
// the processor again (to call the guest) before it lets go. Without the gate it is a plain recursive mutex.
class GuestRecursiveMutex {
public:
    void lock() {
        if (mutex_.try_lock()) return;
        { const GuestCpuGate::Sleep sleep; }
        mutex_.lock();
    }
    bool try_lock() { return mutex_.try_lock(); }
    void unlock() { mutex_.unlock(); }

private:
    std::recursive_mutex mutex_;
};

}  // namespace temp_recomp
