#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <emmintrin.h>

namespace temp_recomp {
inline bool TextureStageRangeChanged(const uint32_t* state, const uint32_t* source) noexcept {
    const auto difference = [&](size_t offset) {
        return _mm_xor_si128(
            _mm_loadu_si128(reinterpret_cast<const __m128i*>(state + offset)),
            _mm_loadu_si128(reinterpret_cast<const __m128i*>(source + offset)));
    };
    // Three unaligned comparisons cover the eleven words, with one overlap.
    const auto result = _mm_or_si128(_mm_or_si128(difference(0), difference(4)), difference(7));
    return _mm_movemask_epi8(_mm_cmpeq_epi8(result, _mm_setzero_si128())) != 0xffff;
}

template<size_t SamplerWords, size_t PixelWords, class Mark>
uint8_t RefreshTextureStageWords(uint32_t* state, const uint32_t* source, Mark&& mark) {
    static_assert(SamplerWords == 11 && PixelWords == 11);
    constexpr size_t bytes = SamplerWords * sizeof(uint32_t);
    const bool sampler = TextureStageRangeChanged(state, source);
    const bool pixel = TextureStageRangeChanged(state + SamplerWords, source + SamplerWords);
    if (sampler) {
        std::memcpy(state, source, bytes);
        mark(state, bytes);
    }
    if (pixel) {
        std::memcpy(state + SamplerWords, source + SamplerWords, bytes);
        mark(state + SamplerWords, bytes);
    }
    return uint8_t(sampler) + 2 * uint8_t(pixel);
}
} // namespace temp_recomp

