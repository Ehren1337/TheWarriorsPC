#pragma once

#include <cstdint>
#include "audio_stereo_sample.h"

#if (defined(__SSE2__) || defined(_M_X64)) && !defined(__FMA__)
#include <emmintrin.h>
#endif

namespace temp_recomp {

#if (defined(__SSE2__) || defined(_M_X64)) && !defined(__FMA__)
inline constexpr bool kAudioPcm16Simd = true;

template<unsigned Channels>
inline void MixPcm16Block(const uint8_t* source, float* output, uint32_t frames,
                          const float (&gains)[2][2]) {
    static_assert(Channels == 1 || Channels == 2);
    const __m128 gain_a = _mm_setr_ps(gains[0][0], gains[0][1], gains[0][0], gains[0][1]);
    const __m128 gain_b = _mm_setr_ps(gains[1][0], gains[1][1], gains[1][0], gains[1][1]);
    const __m128 scale = _mm_set1_ps(1.0f / 32768.0f);
    const __m128i zero = _mm_setzero_si128();
    auto add_frames = [&](float* dest, __m128 a, __m128 b) {
        const auto add = _mm_add_ps(_mm_mul_ps(a, gain_a), _mm_mul_ps(b, gain_b));
        _mm_storeu_ps(dest, _mm_add_ps(_mm_loadu_ps(dest), add));
    };
    auto convert_stereo = [&](float* dest, __m128i pair) {
        const auto samples = _mm_mul_ps(_mm_cvtepi32_ps(pair), scale);
        add_frames(dest, _mm_shuffle_ps(samples, samples, _MM_SHUFFLE(2, 2, 0, 0)),
                   _mm_shuffle_ps(samples, samples, _MM_SHUFFLE(3, 3, 1, 1)));
    };

    // Exactly four complete source frames per iteration. The caller owns the
    // contiguous PCM span and handles the scalar tail and playback boundaries.
    for (uint32_t frame = 0; frame < frames; frame += 4) {
        const auto* bytes = reinterpret_cast<const __m128i*>(source + frame * Channels * 2);
        const auto pcm = Channels == 1 ? _mm_loadl_epi64(bytes) : _mm_loadu_si128(bytes);
        const auto sign = _mm_cmpgt_epi16(zero, pcm);
        const auto first = _mm_unpacklo_epi16(pcm, sign);
        if constexpr (Channels == 1) {
            const auto samples = _mm_mul_ps(_mm_cvtepi32_ps(first), scale);
            const auto low = _mm_shuffle_ps(samples, samples, _MM_SHUFFLE(1, 1, 0, 0));
            const auto high = _mm_shuffle_ps(samples, samples, _MM_SHUFFLE(3, 3, 2, 2));
            add_frames(output + frame * 2, low, low);
            add_frames(output + frame * 2 + 4, high, high);
        } else {
            convert_stereo(output + frame * 2, first);
            convert_stereo(output + frame * 2 + 4, _mm_unpackhi_epi16(pcm, sign));
        }
    }
}
#else
inline constexpr bool kAudioPcm16Simd = false;

template<unsigned Channels>
inline void MixPcm16Block(const uint8_t* source, float* output, uint32_t frames,
                          const float (&gains)[2][2]) {
    static_assert(Channels == 1 || Channels == 2);
    for (uint32_t frame = 0; frame < frames; ++frame) {
        const auto sample = ReadPcmStereoFrame(source + frame * Channels * 2, 16, Channels - 1);
        output[frame * 2] += sample.left * gains[0][0] + sample.right * gains[1][0];
        output[frame * 2 + 1] += sample.left * gains[0][1] + sample.right * gains[1][1];
    }
}
#endif

}  // namespace temp_recomp
