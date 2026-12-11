#pragma once
#include <cstdint>
#include <cstring>

namespace temp_recomp {

// Only finite,normal binary32 inputs are admitted. Their binary64 widening is
// exact and cannot raise SSE invalid/denormal exceptions or depend on RC/DAZ/FTZ.
// Rejected inputs leave output untouched;the caller retains its existing complete
// handling of zeros,subnormals,infinities and NaN sign/payload/quieting.
#if defined(__clang__) || defined(__GNUC__)
__attribute__((always_inline))
#endif
inline bool TryNativeNormalFloatLoad(uint32_t raw, double& output) noexcept {
#if defined(__SSE2__) && (defined(__clang__) || defined(__GNUC__))
    __asm__ volatile("" : "+r"(raw));
    const unsigned exponent = (raw >> 23) & 255;
    if (exponent - 1u >= 254u) return false;
    float input;
    std::memcpy(&input, &raw, sizeof(input));
    double value;
    // Volatile prevents speculation on a rejected signaling NaN or denormal.
    __asm__ volatile("cvtss2sd %1,%0" : "=x"(value) : "x"(input));
    output = value;
    return true;
#else
    (void)raw;
    (void)output;
    return false;
#endif
}

} // namespace temp_recomp
