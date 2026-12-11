// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace temp_recomp {

inline constexpr unsigned kAudioGpBinCount = 32;
inline constexpr unsigned kAudioGpFrameSamples = 32;
inline constexpr unsigned kAudioGpSpeakerCount = 6;
inline constexpr unsigned kAudioGpOutputWords = kAudioGpFrameSamples * kAudioGpSpeakerCount;

inline uint32_t InterleaveAudioGpSpeakers(std::span<const uint32_t, kAudioGpOutputWords> planes,
                                         std::span<float, kAudioGpOutputWords> output) noexcept {
    uint32_t nonzero = 0;
    for (unsigned frame = 0; frame < kAudioGpFrameSamples; ++frame) {
        for (unsigned channel = 0; channel < kAudioGpSpeakerCount; ++channel) {
            const auto word = planes[channel * kAudioGpFrameSamples + frame] & 0xffffffu;
            nonzero += word != 0;
            const int32_t sample = int32_t(word ^ 0x800000u) - 0x800000;
            output[frame * kAudioGpSpeakerCount + channel] = float(sample) * 0x1p-23f;
        }
    }
    return nonzero;
}

struct AudioGpMixBlock {
    using Words = std::array<std::array<uint32_t, kAudioGpFrameSamples>, kAudioGpBinCount>;
    std::array<std::array<float, kAudioGpFrameSamples>, kAudioGpBinCount> bins{};

    void Encode(Words& words) const {
        for (unsigned bin = 0; bin < kAudioGpBinCount; ++bin) {
            for (unsigned sample = 0; sample < kAudioGpFrameSamples; ++sample) {
                const float input = bins[bin][sample];
                uint32_t word = 0;
                if (input >= float(0x7fffff) * 0x1p-23f) word = 0x7fffff;
                else if (input <= -1.0f) word = 0x800000;
                else if (!std::isnan(input)) word = uint32_t(std::lrint(input * 0x1p23f)) & 0xffffff;
                words[bin][sample] = word;
            }
        }
    }
};

// Each hardware slot chooses one input channel and one destination bin.
// Keep the slot order even when several sends name the same destination.
class AudioGpVoiceSends {
    struct Send {
        uint8_t bin;
        uint8_t channel;
        float gain;
    };
    std::array<Send, 8> sends_{};
    unsigned count_ = 0;

public:
    template<class Gain>
    static AudioGpVoiceSends Capture(unsigned channels, std::span<const uint8_t> bins,
                                    bool has_output_route, Gain gain) {
        AudioGpVoiceSends result;
        if (channels < 1 || channels > 2 || bins.size() > result.sends_.size())
            throw std::invalid_argument("Unsupported GP voice channel or mix-send count");
        for (unsigned slot = 0; slot < bins.size(); ++slot) {
            const uint8_t bin = bins[slot];
            if (bin >= kAudioGpBinCount)
                throw std::invalid_argument("Invalid GP mix bin");
            // Bin 31 on a routed voice is already delivered to its owner.
            if (has_output_route && bin == 31) continue;
            result.sends_[result.count_++] = {bin, uint8_t(slot % channels), gain(bin)};
        }
        return result;
    }

    void Mix(AudioGpMixBlock& block, unsigned index, float left, float right) const noexcept {
        const float sample[]{left, right};
        for (unsigned slot = 0; slot < count_; ++slot) {
            const auto& send = sends_[slot];
            block.bins[send.bin][index] += sample[send.channel] * send.gain;
        }
    }
};

}  // namespace temp_recomp
