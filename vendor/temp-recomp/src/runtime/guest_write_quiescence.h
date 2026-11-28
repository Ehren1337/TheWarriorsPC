#pragma once

#include "deferred_access_observer.h"

#include <atomic>
#include <cstdint>
#include <exception>

namespace temp_recomp {

// Cooperative exclusion for a single guest execution domain. Enter at
// every host-to-guest boundary. Only callback-free work without guest
// memory access can temporarily leave that domain. Native I/O and host
// writers outside guest execution need independent admission.
class GuestWriteQuiescence final {
    struct Participant {
        GuestWriteQuiescence* owner;
        bool running = true;
        bool copying = false;
    };

    static constexpr uint32_t Capturing = UINT32_MAX;
    static_assert(std::atomic<uint32_t>::is_always_lock_free);
    static inline thread_local Participant* current_ = nullptr;
    std::atomic<uint32_t> running_{0};
    const DeferredAccessObserver* observer_;

    void Resume() noexcept {
        auto active = running_.load(std::memory_order_acquire);
        for (;;) {
            if (active == Capturing) {
                running_.wait(Capturing, std::memory_order_acquire);
                active = running_.load(std::memory_order_acquire);
            } else {
                if (active == Capturing - 1) std::terminate();
                if (running_.compare_exchange_weak(active, active + 1, std::memory_order_acq_rel)) {
                    if (observer_) observer_->BeforeAccess();
                    return;
                }
            }
        }
    }

    void Leave() noexcept { running_.fetch_sub(1, std::memory_order_acq_rel); }

public:
    explicit GuestWriteQuiescence(const DeferredAccessObserver* observer = nullptr) noexcept
        : observer_(observer) {}
    GuestWriteQuiescence(const GuestWriteQuiescence&) = delete;
    GuestWriteQuiescence& operator=(const GuestWriteQuiescence&) = delete;
    bool Observes(const DeferredAccessObserver& observer) const noexcept { return observer_ == &observer; }

    // Bind during runtime initialization, before any thread can join this domain.
    bool BindObserverBeforeUse(const DeferredAccessObserver& observer) noexcept {
        if (running_.load(std::memory_order_relaxed) || (observer_ && observer_ != &observer)) return false;
        observer_ = &observer;
        return true;
    }

    // Native thread termination can bypass stack unwinding. Retire the outer
    // enrollment after the thread finishes publishing guest-visible state.
    static void LeaveTerminatingThread() noexcept {
        if (!current_) return;
        if (!current_->running || current_->copying) std::terminate();
        auto* owner = current_->owner;
        current_ = nullptr;
        owner->Leave();
    }

    class Execution {
    public:
        explicit Execution(GuestWriteQuiescence& owner) noexcept : participant_{&owner} {
            if (current_) {
                if (current_->owner != &owner || !current_->running || current_->copying) std::terminate();
                return;
            }
            owner.Resume();
            current_ = &participant_;
        }
        Execution(const Execution&) = delete;
        Execution& operator=(const Execution&) = delete;
        ~Execution() {
            if (current_ != &participant_) return;
            if (!participant_.running || participant_.copying) std::terminate();
            current_ = nullptr;
            participant_.owner->Leave();
        }
    private:
        Participant participant_;
    };

    // Suspend participation only for a region with no guest code or memory
    // access. Restore it before consuming guest state or issuing callbacks.
    class NoGuestAccess {
    public:
        NoGuestAccess() noexcept : participant_(current_) {
            if (!participant_) return;
            if (!participant_->running || participant_->copying) std::terminate();
            participant_->running = false;
            participant_->owner->Leave();
        }
        NoGuestAccess(const NoGuestAccess&) = delete;
        NoGuestAccess& operator=(const NoGuestAccess&) = delete;
        ~NoGuestAccess() {
            if (!participant_) return;
            participant_->owner->Resume();
            participant_->running = true;
        }
    private:
        Participant* const participant_;
    };

    using ParkWhileWaiting = NoGuestAccess;

    class Capture {
        friend class GuestWriteQuiescence;
        explicit Capture(Participant* participant) noexcept : participant_(participant) {}
    public:
        Capture(const Capture&) = delete;
        Capture& operator=(const Capture&) = delete;
        ~Capture() {
            if (!participant_) return;
            participant_->copying = false;
            auto& running = participant_->owner->running_;
            running.store(1, std::memory_order_release);
            running.notify_all();
        }
        explicit operator bool() const noexcept { return participant_ != nullptr; }
    private:
        Participant* const participant_;
    };

    // Snapshot work must be bounded, with mapping and native-writer proofs.
    // The holder cannot call guest code or take a lock needed by a paused
    // thread while it is blocked from reentering guest execution.
    Capture TryCapture() noexcept {
        if (!current_ || current_->owner != this || !current_->running || current_->copying)
            return Capture(nullptr);
        uint32_t alone = 1;
        if (!running_.compare_exchange_strong(alone, Capturing, std::memory_order_acq_rel))
            return Capture(nullptr);
        current_->copying = true;
        return Capture(current_);
    }
};

inline GuestWriteQuiescence& NativeGuestExecutionDomain() noexcept {
    static GuestWriteQuiescence domain;
    return domain;
}

} // namespace temp_recomp
