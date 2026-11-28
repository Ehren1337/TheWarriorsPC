#pragma once

#include <chrono>
#include <cstdint>

namespace temp_recomp {

struct MovieWaitBinding {
    uint32_t service;
    uint32_t acquire_callback;
    uint32_t release_callback;
};

enum class MovieCallback { Service, Acquire, Release };

// One original predicate invocation. Only the complete idle path can ask for
// time. Refusals leave the original return value, stores and control flow alone.
class MovieWaitPass {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto Quantum = std::chrono::microseconds(250);

    explicit MovieWaitPass(MovieWaitBinding binding) noexcept : binding_(binding) {}

    void Refuse() noexcept { phase_ = Phase::Refused; }

    void Compare(uint32_t elapsed, uint32_t threshold, Clock::time_point now) noexcept {
        const int64_t gap = int64_t(int32_t(threshold)) - int64_t(int32_t(elapsed));
        if (phase_ != Phase::Start || gap < 2 || gap > 32) return Refuse();
        compared_at_ = now;
        remaining_ = std::chrono::milliseconds(gap-1);
        phase_ = Phase::Future;
    }

    void EnterCallback(MovieCallback callback, uint32_t target) noexcept {
        switch (callback) {
        case MovieCallback::Service: Advance(Phase::OuterHeld, target == binding_.service, Phase::Service); return;
        case MovieCallback::Acquire: Advance(Phase::Service, target == binding_.acquire_callback, Phase::Acquiring); return;
        case MovieCallback::Release: Advance(Phase::Idle, target == binding_.release_callback, Phase::Releasing); return;
        }
    }

    void KernelLock(bool release, uint32_t handle, uint32_t status) noexcept {
        if (!handle || status != 0) return Refuse();
        if (!release && phase_ == Phase::Future) {
            handle_ = handle;
            phase_ = Phase::OuterHeld;
        } else if (!release) {
            Advance(Phase::Acquiring,handle == handle_, Phase::InnerHeld);
        } else if (phase_ == Phase::Releasing) {
            Advance(Phase::Releasing,handle == handle_, Phase::InnerReleased);
        } else {
            Advance(Phase::ServiceDone,handle == handle_, Phase::OuterReleased);
        }
    }

    void ObserveStore(uint32_t previous, uint32_t value) noexcept {
        Advance(Phase::InnerHeld, previous == value, Phase::Idle);
    }

    void ReturnService(uint32_t result) noexcept {
        Advance(Phase::InnerReleased, result == 0, Phase::ServiceDone);
    }

    bool Complete(uint32_t result) const noexcept {
        return phase_ == Phase::OuterReleased && result == 1;
    }

    uint32_t ReadyHandle(uint32_t result, Clock::time_point now) const noexcept {
        if (!Complete(result) || now < compared_at_) return 0;
        return now-compared_at_ < remaining_-Quantum ? handle_ : 0;
    }

private:
    enum class Phase { Start, Future, OuterHeld, Service, Acquiring, InnerHeld, Idle, Releasing,
                       InnerReleased, ServiceDone, OuterReleased, Refused };

    void Advance(Phase expected, bool matches, Phase next) noexcept {
        phase_ = phase_ == expected && matches ? next : Phase::Refused;
    }

    MovieWaitBinding binding_;
    Phase phase_ = Phase::Start;
    uint32_t handle_ = 0;
    Clock::time_point compared_at_{};
    std::chrono::milliseconds remaining_{};
};

} // namespace temp_recomp
