#pragma once

#include "ieee_crc32.h"

#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
#include <cpuid.h>
#include <immintrin.h>
#endif

namespace temp_recomp {

#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
namespace crc32_detail {

inline bool HasCarrylessMultiply() noexcept {
    static const bool available = [] {
        unsigned eax, ebx, ecx, edx;
        return __get_cpuid(1, &eax, &ebx, &ecx, &edx) && (ecx & bit_PCLMUL);
    }();
    return available;
}


// Bit-reflected IEEE constants for folding across N data bits. The extra
// factor of x aligns the reflected 127-bit multiplication result.
// Method and constants: Gopal et al., Fast CRC Computation Using PCLMULQDQ
// (Intel white paper 323102), bit-reflected example.
constexpr uint64_t IeeeFoldFactor(unsigned power) noexcept {
    uint32_t remainder = 1;
    for (unsigned i = 0; i < power; ++i)
        remainder = (remainder << 1) ^ ((remainder >> 31) ? 0x04c11db7u : 0);
    uint32_t reflected = 0;
    for (unsigned i = 0; i < 32; ++i)
        reflected = (reflected << 1) | ((remainder >> i) & 1u);
    return uint64_t(reflected) << 1;
}

static_assert(IeeeFoldFactor(544) == 0x154442bd4ull &&
              IeeeFoldFactor(480) == 0x1c6e41596ull &&
              IeeeFoldFactor(160) == 0x1751997d0ull &&
              IeeeFoldFactor(96) == 0x0ccaa009eull &&
              IeeeFoldFactor(64) == 0x163cd6124ull);

[[gnu::target("pclmul"), gnu::always_inline]]
inline __m128i Fold128(__m128i current, __m128i next, __m128i factors) noexcept {
    const auto lo = _mm_clmulepi64_si128(current, factors, 0x00);
    const auto hi = _mm_clmulepi64_si128(current, factors, 0x11);
    return _mm_xor_si128(next, _mm_xor_si128(lo, hi));
}

[[gnu::target("pclmul"), gnu::noinline]]
inline uint32_t FoldIeeeSpan(uint32_t remainder, std::span<const uint8_t> input) noexcept {
    // The caller supplies at least four complete vectors. Keep four
    // independent accumulators to avoid chaining each multiply to the next.
    auto load = [](const uint8_t* address) { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(address)); };
    const auto four = _mm_set_epi64x(IeeeFoldFactor(480), IeeeFoldFactor(544));
    auto a = _mm_xor_si128(load(input.data()), _mm_cvtsi32_si128(static_cast<int32_t>(remainder)));
    auto b = load(input.data() + 16);
    auto c = load(input.data() + 32);
    auto d = load(input.data() + 48);
    input = input.subspan(64);
    while (input.size() >= 64) {
        a = Fold128(a, load(input.data()), four);
        b = Fold128(b, load(input.data() + 16), four);
        c = Fold128(c, load(input.data() + 32), four);
        d = Fold128(d, load(input.data() + 48), four);
        input = input.subspan(64);
    }

    const auto one = _mm_set_epi64x(IeeeFoldFactor(96), IeeeFoldFactor(160));
    auto folded = Fold128(Fold128(Fold128(a, b, one), c, one), d, one);
    while (input.size() >= 16) {
        folded = Fold128(folded, load(input.data()), one);
        input = input.subspan(16);
    }

    // Reduce to 64 significant bits, then apply the reflected degree-32
    // Barrett reduction. The upper dword of the low lane is the remainder.
    const auto low_dwords = _mm_setr_epi32(-1, 0, -1, 0);
    const auto fold64 = _mm_set_epi64x(0, IeeeFoldFactor(64));
    const auto stage = _mm_xor_si128(_mm_srli_si128(folded, 8),
                                      _mm_clmulepi64_si128(folded, one, 0x10));
    const auto dividend = _mm_xor_si128(_mm_srli_si128(stage, 4),
        _mm_clmulepi64_si128(_mm_and_si128(stage, low_dwords), fold64, 0x00));
    const auto barrett = _mm_set_epi64x(0x1f7011641ull, 0x1db710641ull);
    const auto quotient = _mm_clmulepi64_si128(_mm_and_si128(dividend, low_dwords), barrett, 0x10);
    const auto correction = _mm_clmulepi64_si128(_mm_and_si128(quotient, low_dwords), barrett, 0x00);
    const auto reduced = static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_srli_si128(_mm_xor_si128(dividend, correction), 4)));
    return IeeeCrc32Update(reduced, input);
}

} // namespace crc32_detail
#endif

inline uint32_t IeeeCrc32UpdateNative(uint32_t remainder, std::span<const uint8_t> input) noexcept {
#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
    if (input.size() >= 128 && crc32_detail::HasCarrylessMultiply())
        return crc32_detail::FoldIeeeSpan(remainder, input);
#endif
    return IeeeCrc32Update(remainder, input);
}

} // namespace temp_recomp

