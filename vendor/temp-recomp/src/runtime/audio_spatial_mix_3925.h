// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>

namespace temp_recomp {

class AudioHrir3925 {
public:
    static constexpr size_t kTaps = 31;
    static constexpr size_t kPacketWords = 16;

private:
    friend class AudioHrirHistory3925;
    std::array<std::array<float, kTaps>, 2> taps{};
    int16_t delay_q9 = 0;

public:
    // Each word holds alternating signed left/right coefficients. The last
    // word holds tap 30 followed by the signed interaural delay in Q6.9.
    static AudioHrir3925 Decode(std::span<const uint32_t, kPacketWords> words) noexcept {
        AudioHrir3925 result;
        for (size_t tap = 0; tap < kTaps; ++tap) {
            const auto pair = words[tap / 2] >> (16 * (tap & 1));
            result.taps[0][tap] = float(std::bit_cast<int8_t>(uint8_t(pair))) / 128.0f;
            result.taps[1][tap] = float(std::bit_cast<int8_t>(uint8_t(pair >> 8))) / 128.0f;
        }
        result.delay_q9 = std::bit_cast<int16_t>(uint16_t(words.back() >> 16));
        return result;
    }

    // The original CPU selector can supply the two ROM table rows directly.
    // Their final bytes encode a delay in whole samples on the far ear.
    static AudioHrir3925 FromTables(std::span<const uint8_t, kTaps + 1> left,
                                    std::span<const uint8_t, kTaps + 1> right,
                                    bool delay_right) noexcept {
        AudioHrir3925 result;
        for (size_t tap = 0; tap < kTaps; ++tap) {
            result.taps[0][tap] = float(std::bit_cast<int8_t>(left[tap])) / 128.0f;
            result.taps[1][tap] = float(std::bit_cast<int8_t>(right[tap])) / 128.0f;
        }
        const int delay = delay_right ? -int(right.back()) : int(left.back());
        result.delay_q9 = std::bit_cast<int16_t>(uint16_t(delay * 512));
        return result;
    }

    bool operator==(const AudioHrir3925&) const = default;
};

inline std::array<uint16_t, 8> UnpackAudioSpatialGains3925(std::span<const uint32_t, 3> words) noexcept {
    std::array<uint16_t, 8> gains{};
    for (size_t i = 0; i < words.size(); ++i) {
        const auto word = words[i];
        gains[i * 2] = uint16_t((word >> 4) & 0xfff);
        gains[i * 2 + 1] = uint16_t(word >> 20);
        gains[6] |= uint16_t((word & 15) << (i * 4));
        gains[7] |= uint16_t(((word >> 16) & 15) << (i * 4));
    }
    return gains;
}

class AudioHrirHistory3925 {
    // One mono history serves both ears. The longest packed delay is 64
    // samples and a fractional delay can read one before its integer tap.
    static constexpr size_t kHistory = AudioHrir3925::kTaps + 64;
    std::array<float, kHistory> samples_{};
    size_t next_ = 0;

    float Read(size_t samples_ago) const noexcept {
        return samples_[samples_ago <= next_ ? next_ - samples_ago : next_ + kHistory - samples_ago];
    }

public:
    std::array<float, 2> Filter(float mono, const AudioHrir3925& response) noexcept {
        samples_[next_] = mono;
        std::array<float, 2> output{};
        for (size_t ear = 0; ear < output.size(); ++ear) {
            const int delay = std::max(0, ear == 0 ? response.delay_q9 : -response.delay_q9);
            const size_t whole = delay / 512;
            const float fraction = float(delay % 512) / 512.0f;
            for (size_t tap = 0; tap < AudioHrir3925::kTaps; ++tap) {
                const auto offset = whole + tap;
                float sample = Read(offset);
                if (fraction > 0.0f) sample += (Read(offset + 1) - sample) * fraction;
                output[ear] += sample * response.taps[ear][tap];
            }
        }
        if (++next_ == kHistory) next_ = 0;
        return output;
    }
};

}  // namespace temp_recomp
