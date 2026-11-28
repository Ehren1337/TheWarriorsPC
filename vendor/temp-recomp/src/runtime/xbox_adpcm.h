#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__SSE4_1__)
#include <smmintrin.h>
#endif

namespace temp_recomp {
namespace xbox_adpcm_detail {

inline constexpr unsigned kNibbleCount = 16;
inline constexpr unsigned kStateBits = 11;
inline constexpr unsigned kStateMask = (1u << kStateBits) - 1;
inline constexpr std::array kStepSizes{
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28,
    31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
    544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};
inline constexpr int kLastStep = static_cast<int>(kStepSizes.size()) - 1;
inline constexpr std::array kIndexChanges{-1, -1, -1, -1, 2, 4, 6, 8};
static_assert(kLastStep * kNibbleCount <= kStateMask);

consteval auto MakeTransitions() {
    std::array<std::int32_t, kStepSizes.size() * kNibbleCount> transitions{};
    for (int index = 0; index <= kLastStep; ++index) {
        const int step = kStepSizes[index];
        for (unsigned code = 0; code < kNibbleCount; ++code) {
            int delta = (step / 8) + ((code & 1) ? step / 4 : 0) +
                        ((code & 2) ? step / 2 : 0) + ((code & 4) ? step : 0);
            if (code & 8) delta = -delta;
            const int next = std::clamp(index + kIndexChanges[code & 7], 0, kLastStep);
            // The upper bits hold the signed delta. The low bits already include the next row's offset.
            transitions[index * kNibbleCount + code] =
                delta * (1 << kStateBits) + next * static_cast<int>(kNibbleCount);
        }
    }
    return transitions;
}

inline constexpr auto kTransitions = MakeTransitions();

inline int Advance(unsigned& row, unsigned code) {
    const auto transition = kTransitions[row + code];
    row = static_cast<unsigned>(transition) & kStateMask;
    return transition >> kStateBits;
}

struct ChannelState {
    int predictor;
    unsigned row;

    explicit ChannelState(const std::uint8_t* header)
        : predictor(std::bit_cast<std::int16_t>(std::uint16_t(header[0] | (header[1] << 8)))),
          row(std::min<int>(header[2], kLastStep) * kNibbleCount) {}

    std::int16_t Append(unsigned code) {
        predictor = std::clamp(predictor + Advance(row, code), -32768, 32767);
        return static_cast<std::int16_t>(predictor);
    }
};

#if defined(__SSE4_1__)
inline void DecodeStereoFront(const std::uint8_t* block, int source_channels, std::int16_t* pcm) {
    const ChannelState left(block);
    const ChannelState right(block + 4);
    *pcm++ = static_cast<std::int16_t>(left.predictor);
    *pcm++ = static_cast<std::int16_t>(right.predictor);
    unsigned left_row = left.row;
    unsigned right_row = right.row;
    auto predictor = _mm_setr_epi32(left.predictor, right.predictor, 0, 0);
    // Deltas can exceed the int16 range. Add them in 32-bit lanes, saturate
    // to PCM16, then widen the saturated predictors for the next nibble.
    const auto append = [&](unsigned l, unsigned r) {
        const auto delta = _mm_setr_epi32(Advance(left_row, l), Advance(right_row, r), 0, 0);
        const auto sum = _mm_add_epi32(predictor, delta);
        const auto samples = _mm_packs_epi32(sum, sum);
        predictor = _mm_cvtepi16_epi32(samples);
        const auto pair = _mm_cvtsi128_si32(samples);
        std::memcpy(pcm, &pair, sizeof(pair));
        pcm += 2;
    };
    for (int group = 1; group <= 8; ++group) {
        const auto* data = block + group * source_channels * 4;
        for (int byte = 0; byte < 4; ++byte) {
            const unsigned l = data[byte], r = data[byte + 4];
            append(l & 15, r & 15);
            append(l >> 4, r >> 4);
        }
    }
}
#endif

inline void DecodeBlock(const std::uint8_t* block, int channels, int lanes, std::int16_t* pcm) {
    for (int channel = 0; channel < lanes; ++channel) {
        ChannelState state(block + channel * 4);
        pcm[channel] = static_cast<std::int16_t>(state.predictor);
        std::size_t output = std::size_t(lanes) + channel;
        for (int group = 1; group <= 8; ++group) {
            const auto* data = block + (group * channels + channel) * 4;
            for (int byte = 0; byte < 4; ++byte) {
                const unsigned codes = data[byte];
                pcm[output] = state.Append(codes & 15);
                output += lanes;
                pcm[output] = state.Append(codes >> 4);
                output += lanes;
            }
        }
    }
}

}  // namespace xbox_adpcm_detail

// A complete block writes 65 interleaved PCM frames for every source channel.
inline void DecodeXboxAdpcmBlock(const std::uint8_t* block, int channels, std::int16_t* pcm) {
    xbox_adpcm_detail::DecodeBlock(block, channels, channels, pcm);
}

// A front-channel block writes 65 frames with one lane for mono or two otherwise.
inline void DecodeXboxAdpcmFront(const std::uint8_t* block, int channels, std::int16_t* pcm) {
#if defined(__SSE4_1__)
    if (channels > 1) return xbox_adpcm_detail::DecodeStereoFront(block, channels, pcm);
#endif
    xbox_adpcm_detail::DecodeBlock(block, channels, std::min(channels, 2), pcm);
}

}  // namespace temp_recomp
