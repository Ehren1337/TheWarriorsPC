#pragma once
// Raster coverage carried forward from the project's bundled Xbox renderer.
// MIT License
//
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "scissor_coverage.h"

#include <bit>
#include <cmath>

namespace temp_recomp {

struct RasterBounds {
    uint32_t x, y, width, height;
};

struct RasterProjection {
    uint32_t logical_width;
    float center_offset;
    uint32_t width, height;
};

namespace raster_coverage_detail {

inline ClipRectangle ReadScissor(const uint32_t* words) {
    return {std::bit_cast<int32_t>(words[0]), std::bit_cast<int32_t>(words[1]),
            std::bit_cast<int32_t>(words[2]), std::bit_cast<int32_t>(words[3])};
}

// Keep wide and multi-region coverage out of the common draw's stack frame.
#if defined(_MSC_VER)
__declspec(noinline)
#elif defined(__GNUC__)
[[gnu::noinline]]
#endif
inline void PlanGeneral(const RasterBounds& bounds, const RasterProjection& projection, float scale,
                        std::span<const uint32_t> words, bool exclusive, ScissorCoverage& out) {
    const auto coordinate = [](float value) {
        if (!std::isfinite(value)) throw std::invalid_argument("Nonfinite native scissor coordinate");
        return int32_t(std::clamp<double>(value, double(INT32_MIN), double(INT32_MAX)));
    };
    const auto rectangle = [&](float left, float top, float right, float bottom) {
        const float offset = projection.center_offset;
        return ClipRectangle{coordinate((left + offset) * scale), coordinate(top * scale),
            coordinate((right + offset) * scale), coordinate(bottom * scale)};
    };
    const auto finish = [&](ClipRectangle region) {
        // Widescreen expansion follows the viewport intersection and precedes
        // target clamping. That order preserves empty edge intersections.
        const auto width = int32_t(projection.width);
        const auto height = int32_t(projection.height);
        const float offset = projection.center_offset;
        if (offset != 0) {
            if (region.left <= coordinate(offset * scale)) region.left = 0;
            if (region.right >= coordinate((float(projection.logical_width) - offset) * scale))
                region.right = width;
        }
        return ClipRectangle{std::clamp(region.left, 0, width), std::clamp(region.top, 0, height),
            std::clamp(region.right, 0, width), std::clamp(region.bottom, 0, height)};
    };
    const float left = float(bounds.x), top = float(bounds.y);
    const auto viewport = rectangle(left, top, left + float(bounds.width), top + float(bounds.height));
    const auto clipped_bounds = finish(viewport);
    std::array<ClipRectangle, 8> regions;
    const size_t count = words.size() / 4;
    for (size_t i = 0; i < count; ++i) {
        const auto raw = ReadScissor(words.data() + i * 4);
        const auto projected = rectangle(float(raw.left), float(raw.top), float(raw.right), float(raw.bottom));
        regions[i] = finish(IntersectClip(viewport, projected));
    }
    PlanScissorCoverage(clipped_bounds, std::span(regions.data(), count), exclusive, out);
}

// With zero origin, the viewport's width and height are also its endpoints.
// For this exact match, both rectangles would project to the same pixels.
inline bool MatchesOriginViewport(RasterBounds bounds, ClipRectangle scissor) {
    return (bounds.x | bounds.y) == 0 && (scissor.left | scissor.top) == 0 &&
        (scissor.right | scissor.bottom) >= 0 &&
        bounds.width == uint32_t(scissor.right) && bounds.height == uint32_t(scissor.bottom);
}

} // namespace raster_coverage_detail

// Scissor endpoints use the signed bit patterns of Xbox register words.
inline void PlanRasterCoverage(const RasterBounds& bounds, const RasterProjection& projection,
                               std::span<const uint32_t> words, bool exclusive, ScissorCoverage& out) {
    const auto count = words.size();
    // These two exact sizes are already valid. Check the general shape only
    // when a draw needs wider projections or more than one output rectangle.
    if ((count != 0 && (count != 4 || exclusive)) ||
        projection.center_offset != 0 || !projection.logical_width) {
        if (count > 32 || count % 4 != 0)
            throw std::invalid_argument("Invalid native scissor words");
        raster_coverage_detail::PlanGeneral(bounds, projection,
            float(projection.width) / projection.logical_width, words, exclusive, out);
        return;
    }
    const float width = float(projection.width), height = float(projection.height);
    const float scale = width / projection.logical_width;
    const float left = float(bounds.x), top = float(bounds.y);
    auto coverage = ScaleAndClampClip(scale, width, height,
        left, top, left + float(bounds.width), top + float(bounds.height));
    if (!words.empty()) {
        const auto raw = raster_coverage_detail::ReadScissor(words.data());
        if (!raster_coverage_detail::MatchesOriginViewport(bounds, raw)) {
            coverage = IntersectClip(coverage, ScaleAndClampClip(scale, width, height,
                float(raw.left), float(raw.top), float(raw.right), float(raw.bottom)));
        }
    }
    out.count = Nonempty(coverage);
    if (out.count) out.regions[0] = coverage;
}

} // namespace temp_recomp
