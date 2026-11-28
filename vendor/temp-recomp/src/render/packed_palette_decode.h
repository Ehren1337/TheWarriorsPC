// Exact component storage for encoded BGRA palettes. No device or guest state.
#pragma once
#include "gpu_image_decode.h"

namespace temp_recomp {

struct PaletteChannels {
    std::array<uint8_t, 2> shifts{};
    // Shader RGBA order. Component 4 injects zero and component 5 injects one.
    std::array<uint8_t, 4> components{};
    uint8_t stored = 0;
};

inline std::optional<PaletteChannels> FindPaletteChannels(std::span<const uint32_t> palette) {
    if (palette.size() != 256) return {};
    constexpr std::array<uint8_t, 4> bgra_shifts{16, 8, 0, 24};
    uint32_t any = 0, all = ~uint32_t{0};
    for (const auto color : palette) {
        any |= color;
        all &= color;
    }

    PaletteChannels layout;
    for (unsigned channel = 0; channel < bgra_shifts.size(); ++channel) {
        const uint8_t shift = bgra_shifts[channel];
        if (!(any >> shift & 255)) { layout.components[channel] = 4; continue; }
        if ((all >> shift & 255) == 255) { layout.components[channel] = 5; continue; }

        uint8_t source = 0;
        for (; source < layout.stored; ++source) {
            const auto previous = layout.shifts[source];
            bool equal = true;
            for (const auto color : palette) {
                if (((color >> shift) ^ (color >> previous)) & 255) {
                    equal = false;
                    break;
                }
            }
            if (equal) break;
        }
        if (source == layout.stored) {
            if (layout.stored == layout.shifts.size()) return {};
            layout.shifts[layout.stored++] = shift;
        }
        layout.components[channel] = source;
    }
    // An all-constant palette still needs a valid texture view.
    if (!layout.stored) layout.stored = 1;
    return layout;
}

// Store into the initialized ordinary decoder's existing palette upload.
inline bool RemapCompactPalette(std::span<const uint32_t> colors, const PaletteChannels& layout,
                                std::span<uint8_t> output) noexcept {
    if (colors.size() != 256 || output.size() < colors.size_bytes() ||
        layout.stored < 1 || layout.stored > 2 ||
        layout.shifts[0] > 24 || layout.shifts[0] % 8 ||
        layout.shifts[1] > 24 || layout.shifts[1] % 8) return false;
    // The existing shader interprets the table as BGRA. Put the preserved
    // components in the red and green lanes of the upload words.
    const unsigned green = layout.stored == 2 ? layout.shifts[1] : layout.shifts[0];
    for (size_t n = 0; n < colors.size(); ++n) {
        const auto color = colors[n];
        const uint32_t lanes = ((color >> layout.shifts[0]) & 255u) << 16u |
                               ((color >> green) & 255u) << 8u;
        std::memcpy(output.data() + sizeof(lanes) * n, &lanes, sizeof(lanes));
    }
    return true;
}
} // namespace temp_recomp
