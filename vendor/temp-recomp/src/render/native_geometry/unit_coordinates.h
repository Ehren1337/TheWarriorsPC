#pragma once

#include "input.h"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dxgiformat.h>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace temp_recomp {

// Before using a sampler clamp hint, prove the readable extent of every
// active float2. Compare float bit patterns without touching producer FP state.
template<bool WithinVertexStride = false>
inline bool HasUnitTextureCoordinates(const gpu::Assembled& mesh) noexcept {
    if (mesh.native_fetch || !mesh.vertices.empty() || !mesh.vertex_count ||
        mesh.vertex_count > 4096 || mesh.buffer_count > mesh.buffers.size())
        return false;

    constexpr uint32_t sign = 0x80000000u;
    constexpr uint32_t low_magnitude = std::bit_cast<uint32_t>(0.0001f);
    constexpr uint32_t high = std::bit_cast<uint32_t>(1.0001f);
    const auto within_range = [](uint32_t bits) {
        return bits & sign ? (bits & ~sign) <= low_magnitude : bits <= high;
    };
    bool any = false;
    for (unsigned active = mesh.regs; active; active &= active - 1) {
        const auto& element = mesh.elements[std::countr_zero(active)];
        if (element.format != DXGI_FORMAT_R32G32_FLOAT) continue;
        if (element.buffer >= mesh.buffer_count) return false;
        const auto& stream = mesh.buffers[element.buffer];
        const auto element_end = uint32_t(element.offset) + 2 * sizeof(float);
        if (!stream.src || !stream.stride ||
            uint64_t(mesh.vertex_count) * stream.stride > stream.bytes ||
            uint64_t(mesh.vertex_count - 1) * stream.stride + element_end > stream.bytes)
            return false;
        if constexpr (WithinVertexStride) {
            if (element_end > stream.stride) return false;
        }

        uint32_t vertex = 0;
#if defined(__SSE2__) || defined(_M_X64)
        // The existing extent check covers both exact float2 loads.
        // These integer comparisons retain NaN and signed-zero behavior.
        const auto* input = stream.src + element.offset;
        const auto magnitude_bits = _mm_set1_epi32(0x7fffffff);
        const auto positive_limit = _mm_set1_epi32(high);
        const auto limit_difference = _mm_set1_epi32(high ^ low_magnitude);
        for (; vertex + 1 < mesh.vertex_count; vertex += 2) {
            const auto* pair = input + std::size_t(vertex) * stream.stride;
            int64_t first, second;
            std::memcpy(&first, pair, sizeof(first));
            std::memcpy(&second, pair + stream.stride, sizeof(second));
            const auto values = _mm_set_epi64x(second, first);
            const auto magnitude = _mm_and_si128(values, magnitude_bits);
            const auto sign_mask = _mm_srai_epi32(values, 31);
            const auto limit = _mm_xor_si128(positive_limit, _mm_and_si128(sign_mask, limit_difference));
            if (_mm_movemask_epi8(_mm_cmpgt_epi32(magnitude, limit))) return false;
        }
#endif
        for (; vertex < mesh.vertex_count; ++vertex) {
            uint32_t uv[2];
            std::memcpy(uv, stream.src + std::size_t(vertex) * stream.stride + element.offset, sizeof(uv));
            if (!within_range(uv[0]) || !within_range(uv[1])) return false;
        }
        any = true;
    }
    return any;
}

} // namespace temp_recomp
