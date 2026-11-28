#pragma once

#include "target_snapshot.h"
#include "retained_depth.h"
#include "target_axis_projection.h"

#include <vector>

namespace temp_recomp {

// Xbox CPU reads have the logical surface size. A PC target may cover more
// pixels, including additional world space outside the original Xbox frame.
// Read each logical pixel centre once and take both planes from that sample.
inline bool PublishProjectedLinearD24S8(SurfaceMemoryView output, uint32_t width, uint32_t height,
                                        const TargetSnapshot& snapshot) {
    const auto& shape = snapshot.Description();
    if (shape.format != TargetDataFormat::Depth24Stencil8 || shape.logical_width != width ||
        shape.logical_height != height || !ValidSurfaceRows(output, width, height)) return false;
    const auto depth = snapshot.Plane(0);
    const auto stencil = snapshot.Plane(1);
    if (shape.width == width && shape.height == height && shape.offset_x == 0)
        return PublishLinearD24S8(output, width, height, depth, stencil);

    const float doubled_offset = shape.offset_x * 2;
    if (doubled_offset > 16384 || std::trunc(doubled_offset) != doubled_offset) return false;
    const TargetAxisProjection x_axis{width, shape.width, static_cast<uint32_t>(doubled_offset)};
    const TargetAxisProjection y_axis{height, shape.height};

    std::vector<size_t> horizontal(width);
    for (uint32_t x = 0; x < width; ++x)
        horizontal[x] = x_axis.Sample(x);

    const auto output_extent = size_t(height - 1) * output.pitch + size_t(width) * sizeof(uint32_t);
    const auto write = HostWriteExclusion::AdmitNativeStore(output.bytes.data(), output_extent);
    for (uint32_t y = 0; y < height; ++y) {
        const auto row_start = size_t(y_axis.Sample(y)) * shape.width;
        auto* destination = output.bytes.data() + size_t(y) * output.pitch;
        for (uint32_t x = 0; x < width; ++x) {
            const auto pixel = row_start + horizontal[x];
            uint32_t packed;
            std::memcpy(&packed, depth.data() + pixel * sizeof(packed), sizeof(packed));
            packed = packed << 8 | stencil[pixel];
            std::memcpy(destination + size_t(x) * sizeof(packed), &packed, sizeof(packed));
        }
    }
    return true;
}

} // namespace temp_recomp
