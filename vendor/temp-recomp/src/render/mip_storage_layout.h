// Borrowed texture-storage arithmetic. No console fields, pointers or allocation.
#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
namespace temp_recomp {
struct MipStorageRequest {
    uint32_t width_log2, height_log2, depth_log2;
    uint32_t levels, level, layer;
    uint32_t bits_per_texel, pitch_bits_per_texel, minimum_log2;
    uint32_t layer_alignment;
};
struct MipStorageLayout {
    uint32_t offset, pitch, slice_bytes;
    uint32_t width_log2, height_log2, depth_log2;
};
// Layered volumes are deliberately unsupported: a cube face is a 2D mip chain.
// Every intermediate must fit the original 32-bit storage contract. Reject
// overflow instead of silently wrapping an offset or invoking another renderer.
inline std::optional<MipStorageLayout> CalculateMipStorage(const MipStorageRequest& r) {
    if (r.width_log2 > 15 || r.height_log2 > 15 || r.depth_log2 > 15 ||
        !r.levels || r.levels > 16 || r.level >= r.levels ||
        (r.layer && r.depth_log2) || !r.bits_per_texel || r.bits_per_texel > 64 ||
        !r.pitch_bits_per_texel || r.pitch_bits_per_texel > 64 || r.minimum_log2 > 2 ||
        !r.layer_alignment || (r.layer_alignment & (r.layer_alignment - 1))) return {};
    constexpr uint64_t limit = std::numeric_limits<uint32_t>::max();
    auto bytes = [&](uint32_t exponent, uint32_t bits) -> std::optional<uint32_t> {
        if (exponent >= 32) return {};
        const uint64_t product = (uint64_t(1) << exponent) * bits;
        if (product > limit || (product & 7)) return {};
        return uint32_t(product >> 3);
    };
    auto lower = [](uint32_t n) { return n ? n - 1 : 0; };
    uint32_t w = r.width_log2, h = r.height_log2, d = r.depth_log2;
    uint64_t chain = 0, offset = 0;
    for (uint32_t i = 0; i < (r.layer ? r.levels : 0); ++i) {
        auto n = bytes(std::max(w, r.minimum_log2) + std::max(h, r.minimum_log2), r.bits_per_texel);
        if (!n || (chain += *n) > limit) return {};
        w = lower(w); h = lower(h);
    }
    if (r.layer) {
        chain = (chain + r.layer_alignment - 1) & ~(uint64_t(r.layer_alignment) - 1);
        if (chain > limit || (offset = chain * r.layer) > limit) return {};
    }
    w = r.width_log2; h = r.height_log2; d = r.depth_log2;
    for (uint32_t i = 0; i < r.level; ++i) {
        auto n = bytes(std::max(w, r.minimum_log2) + std::max(h, r.minimum_log2) + d, r.bits_per_texel);
        if (!n || (offset += *n) > limit) return {};
        w = lower(w); h = lower(h); d = lower(d);
    }
    auto pitch = bytes(std::max(w, r.minimum_log2), r.pitch_bits_per_texel);
    auto slice = bytes(std::max(w, r.minimum_log2) + std::max(h, r.minimum_log2), r.bits_per_texel);
    if (!pitch || !slice) return {};
    return MipStorageLayout{uint32_t(offset), *pitch, *slice, w, h, d};
}
} // namespace temp_recomp
