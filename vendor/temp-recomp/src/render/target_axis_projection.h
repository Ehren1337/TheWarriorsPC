#pragma once

#include <algorithm>
#include <cstdint>

namespace temp_recomp {

// Sizes come from a validated target description. A widescreen target centers
// the original viewport and may add an odd number of logical columns.
struct TargetAxisProjection {
    uint32_t logical_extent;
    uint32_t native_extent;
    uint32_t extra_extent = 0;

    constexpr uint32_t Boundary(int32_t edge) const {
        const int64_t position = int64_t(edge) * 2 + extra_extent;
        const int64_t extent = (int64_t(logical_extent) + extra_extent) * 2;
        if (position <= 0) return 0;
        if (position >= extent) return native_extent;
        return static_cast<uint32_t>(position * native_extent / extent);
    }

    constexpr uint32_t Sample(uint32_t pixel) const {
        // Pick the host sample nearest the guest pixel center. If rasterization
        // rounded an edge inward, stay within that pixel's rounded interval.
        const uint64_t center = uint64_t(pixel) * 2 + 1 + extra_extent;
        const uint64_t extent = (uint64_t(logical_extent) + extra_extent) * 2;
        const auto nearest = static_cast<uint32_t>((center * native_extent - 1) / extent);
        const uint32_t lower = Boundary(static_cast<int32_t>(pixel));
        const uint32_t upper = Boundary(static_cast<int32_t>(pixel) + 1);
        return lower < upper ? std::clamp(nearest, lower, upper - 1) : nearest;
    }
};

} // namespace temp_recomp
