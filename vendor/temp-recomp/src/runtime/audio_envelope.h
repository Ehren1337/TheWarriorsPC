// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// The voice processor's amplitude envelope (DSENVELOPEDESC), stepped every 32
// samples at 48 kHz. Its times count 16 steps each.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace temp_recomp {

class AudioEnvelope {
public:
    enum class Phase : uint8_t { Off, Delay, Attack, Hold, Decay, Sustain, Release };
    static constexpr uint32_t kStepFrames = 32, kStepsPerUnit = 16;

    struct Shape {
        Phase first = Phase::Off;  // where a started voice enters; Off is the disabled mode
        uint32_t delay = 0, attack = 0, hold = 0, decay = 0, release = 0, sustain = 255;
    };

    void Configure(const Shape& shape) noexcept {
        shape_ = shape;
        if (shape.first == Phase::Off) Stop();
    }
    bool Configured() const noexcept { return shape_.first != Phase::Off; }
    void Start() noexcept {
        if (Configured()) Enter(shape_.first);
    }
    void Stop() noexcept {
        phase_ = Phase::Off;
        gain_ = 1;
    }
    // Starts the release. False when the voice has none and stops at once.
    bool Release() noexcept {
        if (phase_ == Phase::Release) return true;
        if (phase_ == Phase::Off || !shape_.release) return false;
        from_ = gain_;
        Enter(Phase::Release);
        return true;
    }
    bool Running() const noexcept { return phase_ != Phase::Off; }
    bool Releasing() const noexcept { return phase_ == Phase::Release; }
    float Gain() const noexcept { return gain_; }
    // Samples that still take this gain
    uint32_t StepFramesLeft() const noexcept { return kStepFrames - frame_; }
    // True when the release has ended. frames stay inside the step.
    bool Advance(uint32_t frames) noexcept {
        frame_ += frames;
        if (frame_ < kStepFrames) return false;
        frame_ = 0;
        ++step_;
        if (phase_ == Phase::Release && step_ >= Steps(phase_)) {
            Stop();
            return true;
        }
        Update();
        return false;
    }

private:
    uint32_t Steps(Phase phase) const noexcept {
        switch (phase) {
            case Phase::Delay: return shape_.delay * kStepsPerUnit;
            case Phase::Attack: return shape_.attack * kStepsPerUnit;
            case Phase::Hold: return shape_.hold * kStepsPerUnit;
            case Phase::Decay: return shape_.decay * kStepsPerUnit;
            case Phase::Release: return shape_.release * kStepsPerUnit;
            default: return 0;
        }
    }
    void Enter(Phase phase) noexcept {
        phase_ = phase;
        step_ = frame_ = 0;
        Update();
    }
    void Update() noexcept {
        while (phase_ < Phase::Sustain && step_ >= Steps(phase_)) {
            phase_ = Phase(uint8_t(phase_) + 1);
            step_ = 0;
        }
        const float sustain = float(std::min(shape_.sustain, 255u)) / 255;
        const auto progress = [this] { return float(step_) / float(Steps(phase_)); };
        switch (phase_) {
            case Phase::Delay: gain_ = 0; break;
            case Phase::Attack: gain_ = progress(); break;
            case Phase::Decay:  // to -60 dB over its time, as far as the sustain level
                gain_ = std::exp(-6.9078f * progress());
                if (gain_ > sustain) break;
                phase_ = Phase::Sustain;
                [[fallthrough]];
            case Phase::Sustain: gain_ = sustain; break;
            case Phase::Release: gain_ = from_ * std::exp(-6.9078f * progress()); break;
            default: gain_ = 1; break;
        }
    }

    Shape shape_;
    Phase phase_ = Phase::Off;
    uint32_t step_ = 0, frame_ = 0;
    float gain_ = 1, from_ = 1;
};

}  // namespace temp_recomp
