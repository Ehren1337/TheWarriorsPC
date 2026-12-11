#pragma once

#include "xbox_vertex_feedback.h"

#include <d3d12.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>

namespace temp_recomp {

struct FeedbackVertexStream {
    std::span<const std::byte> bytes;
    unsigned count, stride, offset, channels;
};
struct FeedbackTargetExtent { unsigned guest_width, guest_height, width, height; };

namespace feedback_region_detail {

using Vector = std::array<float, 4>;
using Bank = std::array<Vector, 192>;
constexpr double kSingleMargin = 0x1p-22;
constexpr double kReciprocalMargin = 0x1p-19;
constexpr double kSmallestNormal = 0x1p-126;

struct Range {
    double low, high;

    static Range Float(float value) {
        if (std::abs(value) >= kSmallestNormal) return {value, value};
        // Shader arithmetic may flush a subnormal input to signed zero.
        return {std::min(0.0, double(value)), std::max(0.0, double(value))};
    }
    double Magnitude() const { return std::max(std::abs(low), std::abs(high)); }
    Range Expand(double margin) const { return {low - margin, high + margin}; }
    Range Single(double relative = kSingleMargin) const {
        return Expand(Magnitude() * relative + kSmallestNormal);
    }
    Range Add(Range b) const { return Range{low + b.low, high + b.high}.Single(); }
    Range Negate() const { return {-high, -low}; }
    Range Product(Range b) const {
        const auto [least, most] = std::minmax({low*b.low, low*b.high, high*b.low, high*b.high});
        return {least, most};
    }
    Range Product(float scalar) const {
        if (std::abs(scalar) < kSmallestNormal) return Product(Float(scalar));
        return scalar < 0 ? Range{high * scalar, low * scalar} : Range{low * scalar, high * scalar};
    }
    Range Multiply(Range b) const {
        if (b.low < 0) return Product(b).Single();
        return Range{low * (low < 0 ? b.high : b.low), high * (high < 0 ? b.low : b.high)}.Single();
    }
    Range ScalePositive(double scalar) const {
        return Range{low * scalar, high * scalar}.Single();
    }
    Range PositiveInverse() const {
        return Range{1 / high, 1 / low}.Single(kReciprocalMargin);
    }
    Range LegacyEdge(unsigned extent) const {
        Range out = *this;
        // The shader truncates to sixteenths, then moves an edge on the first console
        // pixel center to the first host center (never below 0) and the far one out.
        if (high > .498 && low < .564) out.low = std::min(low, 0.0);
        const double edge = double(extent) - 0.5;
        if (high < edge - .001001 || low > edge + .0636) return out;
        return {std::min(out.low, double(extent)), std::max(high, double(extent))};
    }
};

using Box = std::array<Range, 4>;
inline bool Moderate(float value) {
    return std::isfinite(value) && std::abs(value) <= 0x1p24f;
}

inline bool VertexBox(FeedbackVertexStream stream, Box& box) {
    if (stream.count == 0 || stream.count > 256 || stream.channels < 3 || stream.channels > 4)
        return false;
    const unsigned attribute_bytes = stream.channels * sizeof(float);
    if (stream.stride < attribute_bytes || stream.offset > stream.stride - attribute_bytes ||
        uint64_t(stream.count - 1) * stream.stride + stream.offset + attribute_bytes > stream.bytes.size())
        return false;
    Vector min, max;
    min.fill(std::numeric_limits<float>::infinity());
    max.fill(-std::numeric_limits<float>::infinity());
    for (unsigned n = 0; n < stream.count; ++n) {
        Vector vertex{0, 0, 0, 1};
        std::memcpy(vertex.data(), stream.bytes.data() + size_t(n)*stream.stride + stream.offset,
                    attribute_bytes);
        for (unsigned lane = 0; lane < 4; ++lane) {
            if (!Moderate(vertex[lane])) return false;
            min[lane] = std::min(min[lane], vertex[lane]);
            max[lane] = std::max(max[lane], vertex[lane]);
        }
    }
    for (unsigned lane = 0; lane < 4; ++lane)
        box[lane] = {Range::Float(min[lane]).low, Range::Float(max[lane]).high};
    return true;
}

inline Range Dot(const Box& box, const Vector& row) {
    double low = 0, high = 0, magnitude = 0;
    for (unsigned i = 0; i < 4; ++i) {
        // A zero coefficient contributes zero to both endpoints and the error sum.
        if (row[i] == 0) continue;
        const Range product = box[i].Product(row[i]);
        low += product.low;
        high += product.high;
        magnitude += product.Magnitude();
    }
    // Bound separate multiply/add rounding and reassociation through all
    // four terms. Use the sum of magnitudes to cover cancellation.
    return Range{low, high}.Expand(16*kSingleMargin*magnitude + 16*kSmallestNormal);
}

inline Range Screen(Range dot, float scale, float shift, Range w, Range inverse,
                    unsigned guest, unsigned host, bool flip) {
    const Range window = dot.Product(scale).Single().Multiply(inverse)
        .Add(Range::Float(shift)).LegacyEdge(guest);
    const Range normalized = window.ScalePositive(2).Multiply(Range{double(guest), double(guest)}.PositiveInverse());
    // Equivalent X/Y forms using sign flips. KVsEpilogue applies q *= w
    // before viewport perspective division. Keep both roundings.
    Range clip = normalized.Add({-1, -1}).Multiply(w);
    if (flip) clip = clip.Negate();
    Range ndc = clip.Multiply(inverse);
    if (flip) ndc = ndc.Negate();
    return ndc.Add({1, 1}).ScalePositive(double(host) / 2);
}

}  // namespace feedback_region_detail

inline bool ProjectD3D12FeedbackRegion(FeedbackVertexStream stream, const feedback_region_detail::Bank& bank,
                                       const gpu::FeedbackVertexProjection& projection,
                                       FeedbackTargetExtent extent, D3D12_BOX& rect) {
    using namespace feedback_region_detail;
    if (!extent.guest_width || !extent.guest_height || !extent.width || !extent.height ||
        extent.guest_width > 8192 || extent.guest_height > 8192 ||
        extent.width > 16384 || extent.height > 16384) return false;
    const std::array rows{projection.bias, projection.dot[0], projection.dot[1],
        projection.dot[2], projection.dot[3], projection.scale, projection.shift};
    for (unsigned row : rows) {
        if (row >= bank.size()) return false;
        for (float value : bank[row]) if (!Moderate(value)) return false;
    }
    Box box;
    if (!VertexBox(stream, box)) return false;
    const auto& input = bank[projection.bias];
    for (unsigned i = 0; i < 4; ++i) box[i] = box[i].Add(Range::Float(input[i]));
    const Range clip_w = Dot(box, bank[projection.dot[3]]);
    if (clip_w.low < 0x1p-30 || clip_w.high > 0x1p30) return false;
    // With positive W, clipping and perspective division keep the triangle
    // inside the screen-space bounds of its projected input vertices.
    const Range inverse = clip_w.PositiveInverse();
    const auto& scale = bank[projection.scale];
    const auto& shift = bank[projection.shift];
    const Range x = Screen(Dot(box, bank[projection.dot[0]]), scale[0], shift[0],
                           clip_w, inverse, extent.guest_width, extent.width, false);
    const Range y = Screen(Dot(box, bank[projection.dot[1]]), scale[1], shift[1],
                           clip_w, inverse, extent.guest_height, extent.height, true);
    // Include any sample position in a touched pixel and the rasterizer's
    // subpixel snapping. Clamp before converting to an unsigned coordinate.
    auto coordinate = [](double value, unsigned limit) {
        return unsigned(std::clamp(value, 0., double(limit)));
    };
    rect = {coordinate(std::floor(x.low) - 1, extent.width),
            coordinate(std::floor(y.low) - 1, extent.height), 0,
            coordinate(std::ceil(x.high) + 1, extent.width),
            coordinate(std::ceil(y.high) + 1, extent.height), 1};
    return true;
}

// At most one live snapshot is tracked, and only until the next list reset.
// A snapshot and primary resource are both matched before a partial copy.
class D3D12FeedbackRegion {
public:
    bool Tracks(const ID3D12Resource* source) const noexcept { return source && source == source_; }

    const D3D12_BOX* Pending(const ID3D12Resource* source, const ID3D12Resource* copy) const noexcept {
        return Tracks(source) && copy == copy_ ? &pending_ : nullptr;
    }

    void Reset() noexcept { source_ = copy_ = nullptr; }
    void Dirty(const ID3D12Resource* source) noexcept {
        if (Tracks(source)) Reset();
    }

    void Refreshed(ID3D12Resource* source, ID3D12Resource* copy) noexcept {
        source_ = source;
        copy_ = copy;
        pending_ = {0, 0, 0, 0, 0, 1};
    }

    void Wrote(const ID3D12Resource* source, const D3D12_BOX& bounds,
               unsigned width, unsigned height) noexcept {
        if (!Tracks(source)) return;
        if (bounds.left >= bounds.right || bounds.top >= bounds.bottom) return;
        if (pending_.right == 0) {
            pending_ = bounds;
        } else {
            pending_.left = std::min(pending_.left, bounds.left);
            pending_.top = std::min(pending_.top, bounds.top);
            pending_.right = std::max(pending_.right, bounds.right);
            pending_.bottom = std::max(pending_.bottom, bounds.bottom);
        }
        // Stop computing bounds once the window is no longer small.
        if (4 * uint64_t(pending_.right - pending_.left) * (pending_.bottom - pending_.top) >=
            uint64_t(width) * height) Reset();
    }

private:
    ID3D12Resource* source_ = nullptr;
    ID3D12Resource* copy_ = nullptr;
    D3D12_BOX pending_{};
};

}  // namespace temp_recomp
