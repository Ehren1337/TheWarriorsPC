// Source-format adapter; native storage arithmetic lives in the shared renderer.
#pragma once
#include "../../../../src/render/mip_storage_layout.h"
namespace xdk {
struct PixelContainerLayout {
    uint32_t data, pitch, slice_bytes, format, size;
};
// format_entry is borrowed from the detected library's table. Neither its address
// nor title-specific bytes belong in this helper. No memory or output is mutated.
inline std::optional<PixelContainerLayout> CalculatePixelContainerLayout(
    uint32_t data, uint32_t format, uint32_t size, uint32_t face, uint32_t level,
    uint8_t format_entry) {
    data |= 0x80000000u;
    if (size) {
        const uint32_t pitch = ((size >> 24) + 1) * 64;
        return PixelContainerLayout{data, pitch, pitch * (((size >> 12) & 4095) + 1), format, size};
    }
    if (face > 5) return {};
    const uint32_t kind = (format >> 8) & 255;
    const bool block = kind == 12 || kind == 14 || kind == 15;
    const uint32_t bits = format_entry & 0x3c;
    auto layout = temp_recomp::CalculateMipStorage({
        (format >> 20) & 15, (format >> 24) & 15, format >> 28,
        (format >> 16) & 15, level, face, bits,
        kind == 12 ? 16u : block ? 32u : bits, block ? 2u : 0u, 128});
    if (!layout || uint64_t(data) + layout->offset > 0xffffffffu) return {};
    const uint32_t mip_format = (format & 0xfffff) | (layout->width_log2 << 20) |
        (layout->height_log2 << 24) | (layout->depth_log2 << 28);
    return PixelContainerLayout{data + layout->offset, layout->pitch, layout->slice_bytes, mip_format, size};
}
} // namespace xdk
