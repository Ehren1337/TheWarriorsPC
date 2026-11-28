#pragma once

#include <cstdint>

namespace temp_recomp {

// Unsigned subtraction carries across the unused axis bits. Masking leaves
// the next coordinate in that axis, including rollover and one-texel axes.
constexpr uint32_t NextMortonCoordinate(uint32_t coordinate, uint32_t mask) noexcept {
    return (coordinate - mask) & mask;
}

template<class Visit>
void WalkMortonTexels(uint32_t width, uint32_t height, uint32_t depth,
                     uint32_t x_mask, uint32_t y_mask, uint32_t z_mask, Visit visit) {
    uint32_t z_offset = 0;
    for (uint32_t z = 0; z < depth; ++z, z_offset = NextMortonCoordinate(z_offset, z_mask)) {
        uint32_t y_offset = 0;
        for (uint32_t y = 0; y < height; ++y, y_offset = NextMortonCoordinate(y_offset, y_mask)) {
            const uint32_t slice_row = z_offset | y_offset;
            uint32_t x_offset = 0;
            for (uint32_t x = 0; x < width; ++x, x_offset = NextMortonCoordinate(x_offset, x_mask))
                visit(slice_row | x_offset);
        }
    }
}

} // namespace temp_recomp
