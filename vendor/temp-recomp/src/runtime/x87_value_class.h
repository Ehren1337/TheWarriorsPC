#pragma once
#include <cstdint>

namespace temp_recomp {

// Classify the VALUE represented by a binary64-backed x87 stack entry, after
// exact widening to the architectural extended register format. All nonzero
// finite binary64 values, including binary64 subnormals, are normal there.
// Return only C3/C2/C1/C0; no host FP operations, state changes or allocations.
// Empty/unsupported extended-register tags are outside this existing value model.
inline uint16_t X87ClassForBinary64(uint64_t raw) noexcept {
#if defined(__clang__) || defined(__GNUC__)
    // Keep classification in integer registers when inlined after a bit copy.
    __asm__ volatile("" : "+r"(raw));
#endif
    const uint16_t sign = uint16_t((raw >> 63) << 9);
    const uint64_t magnitude = raw & 0x7fffffffffffffffull;
    const unsigned exponent = unsigned((raw >> 52) & 0x7ff);
    if (exponent == 0x7ff) {
        return uint16_t(sign | ((raw & 0xfffffffffffffull) ? 0x0100 : 0x0500));
    }
    return uint16_t(sign | (magnitude ? 0x0400 : 0x4000));
}

} // namespace temp_recomp
