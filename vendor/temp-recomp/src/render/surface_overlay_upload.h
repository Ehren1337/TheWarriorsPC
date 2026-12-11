#pragma once

#include "surface_rows.h"
#include <algorithm>
#include <array>
#include <bit>
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace temp_recomp {

// Construct an opaque overlay for edited BGRA pixels directly in the GPU
// upload rows. Write each destination byte once, with no reads from that
// potentially write-combined memory. The snapshot is separate CPU storage,
// and pitch padding belongs to the caller.
inline bool StageSurfaceOverlayRows(SurfaceMemoryView source, uint32_t width, uint32_t height,
                                    std::span<uint8_t> snapshot, SurfaceMemoryView upload) {
    const size_t row_bytes = size_t(width) * 4;
    if (!ValidSurfaceRows(source, width, height) || !ValidSurfaceRows(upload, width, height) ||
        uint64_t(row_bytes) * height > snapshot.size()) return false;

    constexpr uint32_t alpha = std::endian::native == std::endian::little ? 0xff000000u : 0xffu;
    std::array<uint32_t, 64> block;
    for (uint32_t y = 0; y < height; ++y) {
        const auto* current = source.bytes.data() + size_t(y) * source.pitch;
        auto* previous = snapshot.data() + size_t(y) * row_bytes;
        auto* destination = upload.bytes.data() + size_t(y) * upload.pitch;
        if (std::memcmp(current, previous, row_bytes) == 0) {
            std::memset(destination, 0, row_bytes);
            continue;
        }
        for (uint32_t x = 0; x < width;) {
            const uint32_t count = std::min(width - x, uint32_t(block.size()));
            uint32_t i = 0;
#if defined(__x86_64__) || defined(_M_X64)
            const auto opaque = _mm_set1_epi32(static_cast<int32_t>(alpha));
            for (; i + 4 <= count; i += 4) {
                const size_t offset = size_t(x + i) * 4;
                __m128i pixels, old;
                std::memcpy(&pixels, current + offset, sizeof(pixels));
                std::memcpy(&old, previous + offset, sizeof(old));
                const auto unchanged = _mm_cmpeq_epi32(pixels, old);
                if (_mm_movemask_epi8(unchanged) != 0xffff)
                    std::memcpy(previous + offset, &pixels, sizeof(pixels));
                const auto overlay = _mm_andnot_si128(unchanged, _mm_or_si128(pixels, opaque));
                std::memcpy(block.data() + i, &overlay, sizeof(overlay));
            }
#endif
            for (; i < count; ++i) {
                const size_t offset = size_t(x + i) * 4;
                uint32_t pixel, old;
                std::memcpy(&pixel, current + offset, sizeof(pixel));
                std::memcpy(&old, previous + offset, sizeof(old));
                if (pixel != old) std::memcpy(previous + offset, &pixel, sizeof(pixel));
                block[i] = pixel == old ? 0 : pixel | alpha;
            }
            std::memcpy(destination + size_t(x) * 4, block.data(), size_t(count) * 4);
            x += count;
        }
    }
    return true;
}

} // namespace temp_recomp

