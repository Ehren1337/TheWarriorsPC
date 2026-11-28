// Independent GPU binary64 square-root shader source.
// Requires Shader Model 6.0, Int64ShaderOps and binary64 bit-cast support.
// Returns nearest binary64 bits; it does not publish x87 status or exceptions.
// NaNs retain sign/payload and are quieted; negative nonzero inputs produce -qNaN.
// Callers must separately qualify guest control modes, ownership and visibility.
#pragma once
#include <string_view>

namespace temp_recomp {
inline constexpr std::string_view GpuBinary64SqrtHlsl() noexcept {
    return R"hlsl(
#ifndef TEMP_RECOMP_GPU_BINARY64_SQRT
#define TEMP_RECOMP_GPU_BINARY64_SQRT
uint64_t temp_recomp_sqrt64_bits(uint2 bits) {
    uint64_t raw = (uint64_t(bits.y) << 32u) | uint64_t(bits.x);
    const uint64_t fraction_mask = (uint64_t(1u) << 52u) - 1u;
    uint64_t fraction = raw & fraction_mask;
    uint exponent = (bits.y >> 20u) & 2047u;
    if (exponent == 2047u) {
        if (fraction != 0u) return raw | (uint64_t(1u) << 51u);
        return (bits.y & 0x80000000u) != 0u ? uint64_t(0xfff80000u) << 32u : raw;
    }
    if (exponent == 0u && fraction == 0u) return raw;
    if ((bits.y & 0x80000000u) != 0u) return uint64_t(0xfff80000u) << 32u;
    int power = int(exponent) - 1023;
    uint64_t mantissa = fraction | (uint64_t(1u) << 52u);
    if (exponent == 0u) {
        uint high = uint(fraction >> 32u), low = uint(fraction);
        uint highest = high != 0u ? 32u + uint(firstbithigh(high)) : uint(firstbithigh(low));
        uint shift = 52u - highest;
        mantissa = fraction << shift;
        power = -1022 - int(shift);
    }
    if ((power & 1) != 0) { mantissa <<= 1u; --power; }
    // The radicand is mantissa << 52, at most 106 bits. Process 53 base-four
    // digits without 128-bit storage. After a step, remainder < 2*root+1;
    // all intermediates therefore fit in 64 bits.
    uint64_t root = 0u, remainder = 0u;
    [loop] for (int pair = 52; pair >= 0; --pair) {
        uint shift = uint(max(0, pair * 2 - 52));
        uint64_t digit = pair >= 26 ? (mantissa >> shift) & 3u : 0u;
        remainder = (remainder << 2u) | digit;
        uint64_t trial = (root << 2u) | 1u;
        root <<= 1u;
        if (remainder >= trial) { remainder -= trial; root |= 1u; }
    }
    // sqrt(N) > root+1/2 exactly when remainder > root. An exact tie cannot
    // occur: integer N cannot equal (root+1/2)^2, whose fractional part is .25.
    if (remainder > root) ++root;
    int result_power = power / 2;
    if (root == (uint64_t(1u) << 53u)) { root >>= 1u; ++result_power; }
    return (uint64_t(result_power + 1023) << 52u) | (root & fraction_mask);
}
double temp_recomp_sqrt64_nearest(double value) {
    uint low, high;
    asuint(value, low, high);
    uint64_t raw = temp_recomp_sqrt64_bits(uint2(low, high));
    return asdouble(uint(raw), uint(raw >> 32u));
}
#endif
)hlsl";
}
}
