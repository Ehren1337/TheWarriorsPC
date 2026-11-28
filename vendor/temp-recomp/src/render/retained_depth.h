#pragma once

#include "surface_rows.h"
#include "../runtime/host_write_exclusion.h"

#include <cstring>
#include <span>

namespace temp_recomp {

// D3D12 transfers 24-bit UNORM depth in the low bits of a 32-bit plane
// and supplies a separate byte per stencil value. LIN_D24S8 uses the
// opposite placement, with depth above the stencil byte.
inline bool PublishLinearD24S8(SurfaceMemoryView output, uint32_t width, uint32_t height,
                               std::span<const uint8_t> depth, std::span<const uint8_t> stencil) {
    if (!ValidSurfaceRows(output, width, height)) return false;
    const auto pixels = size_t(width) * height;
    if (depth.size() / sizeof(uint32_t) != pixels || depth.size() % sizeof(uint32_t) ||
        stencil.size() != pixels) return false;

    const auto extent = size_t(height - 1) * output.pitch + size_t(width) * sizeof(uint32_t);
    const auto write = HostWriteExclusion::AdmitNativeStore(output.bytes.data(), extent);
    for (uint32_t y = 0; y < height; ++y) {
        auto* row = output.bytes.data() + size_t(y) * output.pitch;
        for (uint32_t x = 0; x < width; ++x) {
            const auto pixel = size_t(y) * width + x;
            uint32_t packed;
            std::memcpy(&packed, depth.data() + pixel * sizeof(packed), sizeof(packed));
            packed = packed << 8 | stencil[pixel];
            std::memcpy(row + size_t(x) * sizeof(packed), &packed, sizeof(packed));
        }
    }
    return true;
}

} // namespace temp_recomp
