#pragma once

#include <cstdint>
#include <optional>

#if defined(__SSE4_1__) && (defined(__clang__) || defined(__GNUC__))
#include <algorithm>
#include <bit>
#include <smmintrin.h>
#endif

namespace temp_recomp {

struct SignedVertexQuantization {
    uint32_t scale;
    uint32_t scaled_bits;
    int32_t integer;
    double residue;
    uint32_t residue_bits;
    uint32_t clamped;
    uint32_t packed;
};

// Scale and truncate a binary32 component, then clamp to a signed 10- or
// 11-bit field. The scaled value and the fractional residue also describe
// the scratch values left by the original Xbox conversion.
inline std::optional<SignedVertexQuantization> QuantizeSignedVertex(
    uint32_t raw, uint32_t width) noexcept {
#if defined(__SSE4_1__) && (defined(__clang__) || defined(__GNUC__))
    if (width - 10u > 1) return {};
    const uint32_t shift = width - 1;
    const uint32_t exponent = (raw >> 23) & 255;
    const bool zero = (raw & 0x7fffffffu) == 0;
    // This power-of-two multiplication and every following float operation
    // are exact once the scaled normal fits the signed 32-bit conversion.
    if (!zero && (!exponent || exponent + shift >= 158)) return {};
    uint32_t scaled_bits = zero ? raw : raw + (shift << 23);
    // Keep exceptional inputs out of the SSE conversion even when the caller
    // has left host exceptions unmasked.
    __asm__ volatile("" : "+r"(scaled_bits));
    const auto scaled = _mm_set_ss(std::bit_cast<float>(scaled_bits));
    const auto rounded = _mm_round_ss(scaled, scaled, _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
    const auto integer = _mm_cvttss_si32(rounded);
    const auto integral = _mm_cvtsi32_ss(scaled, integer);
    const auto residue = integer ? _mm_sub_ss(scaled, integral) : scaled;
    const int32_t scale = int32_t(1u << shift);
    const auto clamped = uint32_t(std::clamp(integer, -scale, scale - 1));
    return SignedVertexQuantization{
        uint32_t(scale), scaled_bits, integer,
        _mm_cvtsd_f64(_mm_cvtss_sd(_mm_setzero_pd(), residue)),
        std::bit_cast<uint32_t>(_mm_cvtss_f32(residue)),
        clamped, clamped & (uint32_t(2 * scale) - 1),
    };
#else
    (void)raw;
    (void)width;
    return {};
#endif
}

} // namespace temp_recomp
