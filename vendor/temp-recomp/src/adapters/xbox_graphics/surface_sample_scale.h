// Multisampled color targets. The surface format command (NV097 0x0208) names the samples of a pixel in bits
// 12-15. Their storage is a wider (and taller) surface, while viewport, clips, vertices and clears keep counting
// pixels, which the hardware scales. The renderer draws such a target at its storage size.
#pragma once
#include "../../render/native_graphics_state.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <stdexcept>
#include <vector>

namespace xdk {

inline gpu::SampleScale SurfaceSampleScale(uint32_t surface_format) {
    switch (surface_format >> 12 & 15) {
    case 0: return {1, 1};
    case 1: return {2, 1};  // centre and corner
    case 2: return {2, 2};  // offset square
    default: throw std::invalid_argument("Unknown surface sample mode");
    }
}

inline void PublishSurfaceSamples(gpu::State& state, gpu::SampleScale scale) {
    auto& samples = state.surface_clip.samples;
    if (samples == scale) return;
    samples = scale;
    state.Mark(&samples, sizeof(samples));
}

// Clear rectangles in storage pixels; without any, the viewport's. Empty for a target with one sample, whose
// caller's rectangles are right as they are.
inline std::vector<std::array<int32_t, 4>> SampleClearRects(const gpu::State& state, uint32_t count,
                                                            const uint8_t* rects) {
    std::vector<std::array<int32_t, 4>> out;
    const auto scale = state.surface_clip.samples;
    if (scale == gpu::SampleScale{}) return out;
    const auto& v = state.viewport;
    if (!count || !rects) out.push_back({int32_t(v.x), int32_t(v.y), int32_t(v.x + v.w), int32_t(v.y + v.h)});
    else {
        out.resize(count);
        std::memcpy(out.data(), rects, size_t(count) * sizeof(out[0]));
    }
    for (auto& r : out) r = {r[0] * int32_t(scale.x), r[1] * int32_t(scale.y), r[2] * int32_t(scale.x), r[3] * int32_t(scale.y)};
    return out;
}

}  // namespace xdk
