#pragma once

#include <chrono>
#include <cstdint>

namespace temp_recomp {

struct MovieWaitBinding {
    uint32_t service;
    uint32_t acquire_callback;
    uint32_t release_callback;
    uint32_t audio_callback = 0;
};

struct MovieAudioCursor {
    uint64_t generation;
    uint32_t play;
    uint32_t ring_bytes;
    uint32_t minimum_buffered;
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

    void AudioStart(uint32_t target) noexcept {
        if (target)
            Advance(Phase::Start, target == binding_.audio_callback, Phase::AudioAcquiring);
    }

    void EnterAudio(uint32_t target) noexcept {
        Advance(Phase::AudioHeld, target == binding_.audio_callback, Phase::AudioQuery);
    }

    bool ExpectsAudioCursor() const noexcept { return phase_ == Phase::AudioQuery; }

    void ObserveAudioCursor(MovieAudioCursor cursor) noexcept {
        if (!ExpectsAudioCursor()) return;
        if (audio_cursor_.generation || !cursor.generation || cursor.play >= cursor.ring_bytes ||
            !cursor.minimum_buffered || cursor.minimum_buffered >= cursor.ring_bytes) return Refuse();
        audio_cursor_ = cursor;
    }

    void AudioClockStart(Clock::time_point now) noexcept {
        if (!ExpectsAudioCursor() || !audio_cursor_.generation || audio_clock_started_) return Refuse();
        audio_clock_at_ = now;
        audio_clock_started_ = true;
    }

    void ObserveAudioRecovery(uint32_t elapsed, uint32_t interval) noexcept {
        if (!ExpectsAudioCursor() || !audio_clock_started_ || audio_deadline_set_ ||
            interval < 2 || elapsed >= interval) return Refuse();
        // The original publishes its new recovery timestamp after this
        // comparison. The host sample predates the original clock call.
        audio_deadline_ = audio_clock_at_ + std::chrono::milliseconds(interval-1);
        audio_deadline_set_ = true;
    }

    void ObserveAudioFill(uint32_t cursor) noexcept {
        if (!ExpectsAudioCursor() || !audio_deadline_set_ || audio_fill_seen_ ||
            cursor >= audio_cursor_.ring_bytes) return Refuse();
        audio_fill_seen_ = true;
        const uint32_t play = audio_cursor_.play;
        const uint32_t buffered = cursor >= play ? cursor-play : audio_cursor_.ring_bytes-play+cursor;
        if (buffered <= audio_cursor_.minimum_buffered) Refuse();
    }

    void ObserveNoAudioRefill() noexcept {
        Advance(Phase::AudioQuery, audio_fill_seen_, Phase::AudioIdle);
    }

    void ReturnAudio(uint32_t result) noexcept {
        Advance(Phase::AudioIdle, result == 0, Phase::AudioReleasing);
    }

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
        if (!release && phase_ == Phase::AudioAcquiring) {
            audio_handle_ = handle;
            phase_ = Phase::AudioHeld;
        } else if (release && phase_ == Phase::AudioReleasing) {
            Advance(Phase::AudioReleasing, handle == audio_handle_, Phase::Start);
        } else if (!release && phase_ == Phase::Future) {
            if (handle == audio_handle_) return Refuse();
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
        if (audio_handle_ && (now < audio_clock_at_ || now >= audio_deadline_-Quantum)) return 0;
        return now-compared_at_ < remaining_-Quantum ? handle_ : 0;
    }

    uint32_t AudioHandle() const noexcept { return audio_handle_; }
    uint64_t AudioGeneration() const noexcept { return audio_cursor_.generation; }

private:
    enum class Phase { Start, AudioAcquiring, AudioHeld, AudioQuery, AudioIdle, AudioReleasing,
                       Future, OuterHeld, Service, Acquiring, InnerHeld, Idle, Releasing,
                       InnerReleased, ServiceDone, OuterReleased, Refused };

    void Advance(Phase expected, bool matches, Phase next) noexcept {
        phase_ = phase_ == expected && matches ? next : Phase::Refused;
    }

    MovieWaitBinding binding_;
    Phase phase_ = Phase::Start;
    uint32_t handle_ = 0;
    Clock::time_point compared_at_{};
    std::chrono::milliseconds remaining_{};
    uint32_t audio_handle_ = 0;
    MovieAudioCursor audio_cursor_{};
    Clock::time_point audio_clock_at_{}, audio_deadline_{};
    bool audio_clock_started_ = false;
    bool audio_deadline_set_ = false;
    bool audio_fill_seen_ = false;
};

// One original frame-check pass of the later player revision. The host may
// sleep one quantum only when the original compared the elapsed frame time
// with the frame period exactly once, found the next frame at least 2 ms away
// and returned "keep waiting". The sleep never reaches the due time.
class MovieFrameWaitPass {
public:
    using Clock = MovieWaitPass::Clock;
    static constexpr auto Quantum = MovieWaitPass::Quantum;

    void Refuse() noexcept { refused_ = true; }

    void Compare(uint32_t elapsed, uint32_t period, Clock::time_point now) noexcept {
        const int64_t gap = int64_t(int32_t(period)) - int64_t(int32_t(elapsed));
        if (compared_ || int32_t(elapsed) < 0 || gap < 2 || gap > 1000) refused_ = true;
        compared_ = true;
        due_ = now + std::chrono::milliseconds(gap > 1 ? gap-1 : 0);
    }

    bool Ready(uint32_t result, Clock::time_point now) const noexcept {
        return compared_ && !refused_ && result == 1 && now + Quantum < due_;
    }

private:
    Clock::time_point due_{};
    bool compared_ = false;
    bool refused_ = false;
};

} // namespace temp_recomp
