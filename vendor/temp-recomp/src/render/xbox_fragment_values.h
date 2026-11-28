#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <emmintrin.h>

namespace temp_recomp {

inline std::array<float, 4> DecodeXboxArgbUnorm(uint32_t argb) {
    const auto zero = _mm_setzero_si128();
    const auto bytes = _mm_cvtsi32_si128(static_cast<int32_t>(argb));
    const auto channels = _mm_unpacklo_epi16(_mm_unpacklo_epi8(bytes, zero), zero);
    const auto rgba = _mm_shuffle_epi32(channels, _MM_SHUFFLE(3, 0, 1, 2));
    std::array<float, 4> result;
    _mm_storeu_ps(result.data(), _mm_div_ps(_mm_cvtepi32_ps(rgba), _mm_set1_ps(255.0f)));
    return result;
}

struct XboxBumpEnvironment {
    std::array<float, 4> matrix;
    std::array<float, 2> luminance;
};

inline XboxBumpEnvironment DecodeXboxBumpEnvironment(std::span<const uint32_t, 6> words) {
    // Source order is 00, 01, 11, 10. The native shader consumes 00, 01, 10, 11.
    const auto source = _mm_loadu_si128(reinterpret_cast<const __m128i*>(words.data()));
    const auto matrix = _mm_shuffle_epi32(source, _MM_SHUFFLE(2, 3, 1, 0));
    XboxBumpEnvironment result;
    _mm_storeu_ps(result.matrix.data(), _mm_castsi128_ps(matrix));
    std::memcpy(result.luminance.data(), words.data() + 4, sizeof(result.luminance));
    return result;
}

} // namespace temp_recomp

