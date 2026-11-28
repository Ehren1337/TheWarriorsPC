#pragma once

#include "depth_projection.h"
#include "floating_depth_clear.h"
#include "morton_decode.h"
#include "surface_copy.h"

#include <bit>

namespace temp_recomp {

constexpr bool IsFixedDepth(uint32_t format) {
    return format == 0x2a || format == 0x2c || format == 0x2e || format == 0x30;
}

constexpr bool IsDepth16(uint32_t format) {
    return format == 0x2c || format == 0x30;
}

constexpr uint32_t PackedDepthPitch(uint32_t width, uint32_t unit_bytes) {
    return (width * unit_bytes + 3) & ~3u;
}

// D3D12 supplies a 24-bit UNORM depth plane. Calculate nearest D16
// using integer rounding, including values on either side of a boundary.
constexpr uint16_t D24ToD16(uint32_t depth) {
    return static_cast<uint16_t>((uint64_t(depth) * 65535 + 8388607) / 16777215);
}

inline bool PublishPackedDepth(CopyWriteView output, std::span<const uint8_t> source) {
    auto packed = output.layout;
    packed.pitch = PackedDepthPitch(packed.width, packed.unit_bytes);
    packed.order = CopyLayout::Linear;
    const auto extent = CopyMemoryExtent(output.layout);
    if (!extent || extent > output.bytes.size() || uint64_t(packed.pitch) * packed.height != source.size())
        return false;
    if (output.layout.order == CopyLayout::Linear) {
        PublishSurfaceRows(output.bytes.data(), output.layout.pitch, source.data(), packed.pitch,
                           size_t(packed.width) * packed.unit_bytes, packed.height);
        return true;
    }
    return CopySurfacePixels({packed, source}, output, {});
}

template <typename Publish>
inline bool PublishProjectedDepth(CopyWriteView output, const TargetSnapshotDescription& shape, Publish publish) {
    const auto& layout = output.layout;
    const auto extent = CopyMemoryExtent(layout);
    if (!extent || extent > output.bytes.size() || layout.block_width != 1 || layout.block_height != 1 ||
        !shape.width || !shape.height || shape.logical_width != layout.width || shape.logical_height != layout.height)
        return false;
    const auto doubled_offset = shape.offset_x * 2;
    if (!(doubled_offset >= 0 && doubled_offset <= 16384) || std::trunc(doubled_offset) != doubled_offset)
        return false;
    const TargetAxisProjection x_axis{layout.width, shape.width, static_cast<uint32_t>(doubled_offset)};
    const TargetAxisProjection y_axis{layout.height, shape.height};
    std::vector<uint32_t> horizontal(layout.width);
    for (uint32_t x = 0; x < layout.width; ++x) horizontal[x] = x_axis.Sample(x);
    const auto write = HostWriteExclusion::AdmitNativeStore(output.bytes.data(), static_cast<size_t>(extent));
    if (layout.order == CopyLayout::Linear) {
        for (uint32_t y = 0; y < layout.height; ++y) {
            const auto source_row = y_axis.Sample(y);
            for (uint32_t x = 0; x < layout.width; ++x)
                publish(size_t(y) * layout.pitch + size_t(x) * layout.unit_bytes, source_row, horizontal[x]);
        }
    } else {
        uint32_t mx, my;
        CopyMortonMasks(layout.width, layout.height, mx, my);
        uint32_t x = 0, y = 0;
        auto source_row = y_axis.Sample(0);
        WalkMortonTexels(layout.width, layout.height, 1, mx, my, 0, [&](uint32_t offset) {
            publish(size_t(offset) * layout.unit_bytes, source_row, horizontal[x]);
            if (++x == layout.width) {
                x = 0;
                if (++y < layout.height) source_row = y_axis.Sample(y);
            }
        });
    }
    return true;
}

inline bool PublishExactFixedDepth(CopyWriteView output, const TargetSnapshot& snapshot) {
    const auto& layout = output.layout;
    const auto& shape = snapshot.Description();
    if (layout.block_width != 1 || layout.block_height != 1 ||
        (layout.unit_bytes != 2 && layout.unit_bytes != 4) || shape.format != TargetDataFormat::Depth24Stencil8)
        return false;
    if (layout.order == CopyLayout::Linear && layout.unit_bytes == 4)
        return PublishProjectedLinearD24S8({output.bytes, layout.pitch}, layout.width, layout.height, snapshot);
    const auto depth = snapshot.Plane(0);
    const auto stencil = snapshot.Plane(1);
    return PublishProjectedDepth(output, shape, [&](size_t offset, uint32_t sy, uint32_t sx) {
        const size_t source = size_t(sy) * shape.width + sx;
        uint32_t depth24;
        std::memcpy(&depth24, depth.data() + source * 4, sizeof(depth24));
        if (layout.unit_bytes == 2) {
            const auto packed = D24ToD16(depth24 & 0xffffffu);
            std::memcpy(output.bytes.data() + offset, &packed, sizeof(packed));
        } else {
            const uint32_t packed = depth24 << 8 | stencil[source];
            std::memcpy(output.bytes.data() + offset, &packed, sizeof(packed));
        }
    });
}

// Codes 1..65535 share the high bits of a positive float with an offset.
// Compare true zero separately because code 0 is reserved.
inline uint16_t NormalizeToF16Depth(float normalized) {
    constexpr auto base = 0x3c000000u;
    constexpr auto first = std::bit_cast<float>(base + (1u << 11));
    const double value = double(normalized) * 511.9375;
    if (!(value >= first / 2.0)) return 0;
    if (value < first) return 1;
    if (normalized >= 1.0f) return 0xffffu;
    const uint32_t bits = std::bit_cast<uint32_t>(static_cast<float>(value));
    return static_cast<uint16_t>((bits - base + (1u << 10)) >> 11);
}

inline bool PublishFloat16Depth(CopyWriteView output, const TargetSnapshotDescription& shape,
                                std::span<const uint8_t> depth, uint32_t pitch) {
    const auto row = uint64_t(shape.width) * sizeof(float);
    if (output.layout.unit_bytes != 2 || shape.format != TargetDataFormat::Depth32Float ||
        !row || !shape.height || pitch < row || uint64_t(shape.height - 1) * pitch + row > depth.size())
        return false;
    return PublishProjectedDepth(output, shape, [&](size_t offset, uint32_t sy, uint32_t sx) {
        float normalized;
        std::memcpy(&normalized, depth.data() + size_t(sy) * pitch + size_t(sx) * sizeof(float), sizeof(normalized));
        const auto packed = NormalizeToF16Depth(normalized);
        std::memcpy(output.bytes.data() + offset, &packed, sizeof(packed));
    });
}

inline bool PublishExactFloat16Depth(CopyWriteView output, const TargetSnapshot& snapshot) {
    const auto& shape = snapshot.Description();
    return PublishFloat16Depth(output, shape, snapshot.Plane(0), shape.width * sizeof(float));
}

inline bool PublishExactFloat24Depth(CopyWriteView output, const TargetSnapshot& snapshot) {
    const auto& shape = snapshot.Description();
    if (output.layout.unit_bytes != 4 || shape.format != TargetDataFormat::Depth32FloatStencil8)
        return false;
    const auto depth = snapshot.Plane(0);
    const auto stencil = snapshot.Plane(1);
    return PublishProjectedDepth(output, shape, [&](size_t offset, uint32_t sy, uint32_t sx) {
        const size_t source = size_t(sy) * shape.width + sx;
        float native;
        std::memcpy(&native, depth.data() + source * sizeof(native), sizeof(native));
        const uint32_t word = LoadF24DepthCode(native) << 8 | stencil[source];
        std::memcpy(output.bytes.data() + offset, &word, sizeof(word));
    });
}

} // namespace temp_recomp
