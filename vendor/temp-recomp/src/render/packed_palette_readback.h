// Convert mapped compact texture rows directly to the canonical BGRA result.
#pragma once

#include "image_rows.h"
#include "packed_palette_decode.h"
#include <vector>

namespace temp_recomp {

template<unsigned Stored>
inline void ExpandCompactPaletteRow(uint8_t* output, const uint8_t* input, size_t pixels,
                                    const std::array<uint32_t, 2>& lanes, uint32_t opaque) noexcept {
    static_assert(std::endian::native == std::endian::little);
    for (size_t x = 0; x < pixels; ++x) {
        // A lane mask puts a 1 in each destination byte occupied by one source
        // component. Multiplication copies an 8-bit value to those bytes.
        uint32_t color = opaque | (input[x * Stored] * lanes[0]);
        if constexpr (Stored == 2) color |= input[x * Stored + 1] * lanes[1];
        std::memcpy(output + x * sizeof(color), &color, sizeof(color));
    }
}

inline ImageRows ReadCompactPaletteRows(const ImageRows& source, const PaletteChannels& palette,
                                       std::vector<uint8_t>& output) {
    if (palette.stored < 1 || palette.stored > 2 || source.slices != 1 || !source.rows ||
        source.row_bytes % palette.stored || !ImageRegionFits(source.bytes.size(), source.row_pitch,
            source.row_bytes, source.rows, source.slices))
        throw std::runtime_error("Invalid compact palette readback footprint");

    const size_t pixels = source.row_bytes / palette.stored;
    if (pixels > UINT32_MAX / 4 || pixels > SIZE_MAX / 4 / source.rows)
        throw std::length_error("Compact palette readback exceeds the canonical image extent");
    const uint32_t pitch = uint32_t(pixels * 4);
    constexpr std::array<unsigned, 4> bgra_shifts{16, 8, 0, 24};
    std::array<uint32_t, 2> lanes{};
    uint32_t opaque = 0;
    for (unsigned channel = 0; channel < bgra_shifts.size(); ++channel) {
        const unsigned component = palette.components[channel];
        const unsigned shift = bgra_shifts[channel];
        if (component < palette.stored) lanes[component] |= 1u << shift;
        else if (component == 5) opaque |= 255u << shift;
        else if (component != 4) throw std::runtime_error("Invalid compact palette readback component");
    }

    output.resize(size_t(pitch) * source.rows);
    for (uint32_t y = 0; y < source.rows; ++y) {
        auto* row = output.data() + size_t(y) * pitch;
        const auto* input = source.bytes.data() + size_t(y) * source.row_pitch;
        if (palette.stored == 1) ExpandCompactPaletteRow<1>(row, input, pixels, lanes, opaque);
        else ExpandCompactPaletteRow<2>(row, input, pixels, lanes, opaque);
    }
    return {output, pitch, pitch, source.rows, 1};
}

} // namespace temp_recomp
