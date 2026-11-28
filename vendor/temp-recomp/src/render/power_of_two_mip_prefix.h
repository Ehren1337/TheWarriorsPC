#pragma once

#include <algorithm>
#include <bit>
#include <cstdint>

namespace temp_recomp {

// Number of texels before a mip of a nonempty power-of-two 2D image.
// Both axes halve up to the shorter axis, then only the longer axis halves.
// After both axes reach one, each remaining requested mip still has one texel.
constexpr uint64_t PowerOfTwoMipPrefix(uint32_t width, uint32_t height, unsigned levels) {
    if (!levels) return 0;
    const uint64_t base = uint64_t(width) * height;
    const auto paired = unsigned(std::countr_zero(width | height));
    if (levels <= paired + 1) {
        // All terms through the last mip with both axes represented form
        // one geometric series, including the level where one axis reaches one.
        const uint64_t last = base >> (2 * (levels - 1));
        return base + (base - last) / 3;
    }
    const uint32_t long_axis = std::max(width, height) >> paired;
    const auto remaining = levels - paired;
    const auto single = std::min(remaining, unsigned(std::countr_zero(long_axis)));
    const uint64_t paired_difference = base - (base >> (2 * paired));
    return paired_difference + paired_difference / 3
        + 2 * uint64_t(long_axis - (long_axis >> single))
        + remaining - single;
}

} // namespace temp_recomp
