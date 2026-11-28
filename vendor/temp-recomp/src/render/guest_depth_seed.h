#pragma once

#include "fixed_depth_publication.h"
#include "floating_depth_clear.h"
#include "native_graphics_backend.h"

namespace temp_recomp {

// An alias can change how a physical byte range is interpreted. Convert the
// stored Xbox words to the declared native depth/stencil representation.
inline std::shared_ptr<const TargetSnapshot> SeedDepthSnapshot(
    CopyReadView source, uint32_t format, uint32_t width, uint32_t height, uint32_t extra_x, size_t limit)
{
    const auto& layout = source.layout;
    const bool f16 = IsFloat16Depth(format);
    const bool f24 = IsF24Depth(format);
    const bool d16 = IsDepth16(format);
    const auto extent = CopyMemoryExtent(layout);
    if (!extent || extent > source.bytes.size() || (!f16 && !f24 && !IsFixedDepth(format)) ||
        layout.unit_bytes != (f16 || d16 ? 2 : 4) || layout.block_width != 1 || layout.block_height != 1)
        throw std::invalid_argument("Invalid aliased Xbox depth backing");
    const auto native = f16 ? TargetDataFormat::Depth32Float :
        f24 ? TargetDataFormat::Depth32FloatStencil8 : TargetDataFormat::Depth24Stencil8;
    const TargetSnapshotDescription desc{
        layout.width, layout.height, width, height, float(extra_x) * 0.5f, native};
    const auto sizes = TargetSnapshot::PlaneBytes(desc);
    if (sizes[0] > limit || sizes[1] > limit - sizes[0])
        throw std::length_error("Aliased depth upload exceeds the bounded snapshot size");
    std::array<std::vector<uint8_t>,2> planes{std::vector<uint8_t>(sizes[0]), std::vector<uint8_t>(sizes[1])};

    // Invert the floor-rounded guest boundaries used by clears and readback.
    const auto guest_index = [](uint32_t p, uint32_t gpu, uint32_t guest, uint32_t extra) {
        const int64_t position = 2 * (int64_t(p) + 1) * (guest + extra) - int64_t(extra) * gpu - 1;
        return uint32_t(std::clamp(position / (2 * gpu), int64_t(0), int64_t(guest - 1)));
    };
    const bool morton = layout.order == CopyLayout::Morton;
    uint32_t mx = 0, my = 0;
    if (morton) CopyMortonMasks(layout.width, layout.height, mx, my);
    std::vector<uint32_t> columns(width);
    for (uint32_t x = 0; x < width; ++x) {
        const auto gx = guest_index(x, width, layout.width, extra_x);
        columns[x] = morton ? CopyDeposit(gx, mx) * layout.unit_bytes : gx * layout.unit_bytes;
    }
    for (uint32_t y = 0; y < height; ++y) {
        const auto gy = guest_index(y, height, layout.height, 0);
        const size_t row = morton ? size_t(CopyDeposit(gy, my)) * layout.unit_bytes : size_t(gy) * layout.pitch;
        for (uint32_t x = 0; x < width; ++x) {
            uint32_t guest = 0;
            std::memcpy(&guest, source.bytes.data() + row + columns[x], layout.unit_bytes);
            uint32_t depth = guest >> 8;
            if (f24) depth = std::bit_cast<uint32_t>(StoreF24DepthCode(depth));
            if (f16) depth = std::bit_cast<uint32_t>(DecodeF16DepthCode(uint16_t(guest)));
            if (d16) depth = uint32_t((uint64_t(guest) * 16777215 + 32767) / 65535);
            const size_t pixel = size_t(y) * width + x;
            std::memcpy(planes[0].data() + 4 * pixel, &depth, 4);
            if (!f16 && !d16) planes[1][pixel] = uint8_t(guest);
        }
    }
    return std::make_shared<const TargetSnapshot>(desc, std::move(planes), limit);
}

struct GuestAliasTargetSeed final : RetainedRenderTarget {
    std::vector<uint8_t> bytes;
    bool HasNewerGpuContents() const noexcept override { return false; }
};

} // namespace temp_recomp

