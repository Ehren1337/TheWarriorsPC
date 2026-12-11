#pragma once
#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>

namespace temp_recomp {
// Borrowed native image bytes. Caller keeps them readable until CopyImageRows
// returns; this view retains no ownership and is never queued to the GPU.
// Upload destination and source must not overlap.
struct ImageRows {
    std::span<const uint8_t> bytes;
    uint32_t row_pitch = 0, row_bytes = 0, rows = 0, slices = 0;
};
inline bool ImageRegionFits(size_t capacity, size_t pitch, size_t bytes, size_t rows, size_t slices) {
    if (!rows || !slices) return true;
    if (!bytes || !pitch || bytes > pitch || bytes > capacity || rows > SIZE_MAX / slices) return false;
    size_t count = rows * slices;
    return count - 1 <= (capacity - bytes) / pitch;
}
template<size_t Width>
inline void CopyFixedImageRows(uint8_t* destination, size_t destination_pitch,
                               const uint8_t* source, size_t source_pitch, size_t count) noexcept {
    for (size_t row = 0; row < count; ++row)
        std::memcpy(destination + row * destination_pitch, source + row * source_pitch, Width);
}

inline bool CopyImageRows(std::span<uint8_t> output, uint32_t row_pitch, uint32_t rows,
                          uint32_t slices, size_t row_bytes, const ImageRows& source) {
    if (!rows || !slices || !row_bytes) return true;
    if (!ImageRegionFits(output.size(), row_pitch, row_bytes, rows, slices) ||
        !ImageRegionFits(source.bytes.size(), source.row_pitch, source.row_bytes, source.rows, source.slices))
        return false; // Validate both complete regions before writing anything.
    // Complete slices share the same row indexing. Copy only the requested
    // bytes after validating both regions, leaving row padding untouched.
    if (source.rows == rows && source.slices >= slices && source.row_bytes >= row_bytes) {
        const size_t count = size_t(rows) * slices;
        auto* destination = output.data();
        const auto* input = source.bytes.data();
        if (row_pitch == row_bytes && source.row_pitch == row_bytes) {
            std::memcpy(destination, input, count * row_bytes);
            return true;
        }
        if (row_bytes <= 128 && row_pitch != row_bytes) {
            switch (row_bytes) {
            case 8: CopyFixedImageRows<8>(destination, row_pitch, input, source.row_pitch, count); return true;
            case 16: CopyFixedImageRows<16>(destination, row_pitch, input, source.row_pitch, count); return true;
            case 32: CopyFixedImageRows<32>(destination, row_pitch, input, source.row_pitch, count); return true;
            case 64: CopyFixedImageRows<64>(destination, row_pitch, input, source.row_pitch, count); return true;
            case 128: CopyFixedImageRows<128>(destination, row_pitch, input, source.row_pitch, count); return true;
            }
        }
        for (size_t row = 0; row < count; ++row)
            std::memcpy(destination + row * row_pitch, input + row * source.row_pitch, row_bytes);
        return true;
    }
    for (uint32_t z = 0; z < slices; ++z) {
        for (uint32_t y = 0; y < rows; ++y) {
            uint8_t* to = output.data() + (size_t(z) * rows + y) * row_pitch;
            if (z < source.slices && y < source.rows) {
                const uint8_t* from = source.bytes.data() + (size_t(z) * source.rows + y) * source.row_pitch;
                std::memcpy(to, from, std::min<size_t>(source.row_bytes, row_bytes));
            } else std::memset(to, 0, row_bytes);
        }
    }
    return true;
}
inline void CopyRgbaPixelsToBgra(uint8_t* output, const uint8_t* input, size_t pixels) noexcept {
    static_assert(std::endian::native == std::endian::little);
    for (size_t x = 0; x < pixels; ++x) {
        uint32_t rgba;
        std::memcpy(&rgba, input + x * 4, 4);
        const uint32_t bgra = (rgba & 0xff00ff00u) | ((rgba & 0x000000ffu) << 16) | ((rgba >> 16) & 0xffu);
        std::memcpy(output + x * 4, &bgra, 4);
    }
}

// The mapped source may have row padding. The destination contains only pixels.
inline bool CopyRgbaReadbackToBgra(std::span<uint8_t> output, const ImageRows& source) {
    const auto bytes_per_row = source.row_bytes;
    if (bytes_per_row % 4 || !source.rows || !source.slices ||
        !ImageRegionFits(output.size(), bytes_per_row, bytes_per_row, source.rows, source.slices) ||
        !ImageRegionFits(source.bytes.size(), source.row_pitch, bytes_per_row, source.rows, source.slices))
        return false;

    const size_t count = size_t(source.rows) * source.slices;
    if (source.row_pitch == bytes_per_row) {
        CopyRgbaPixelsToBgra(output.data(), source.bytes.data(), count * (bytes_per_row / 4));
    } else {
        for (size_t row = 0; row < count; ++row)
            CopyRgbaPixelsToBgra(output.data() + row * bytes_per_row,
                source.bytes.data() + row * source.row_pitch, bytes_per_row / 4);
    }
    return true;
}

inline bool CopyImageRowsToUpload(std::span<uint8_t> output, uint32_t row_pitch, uint32_t rows,
                                  uint32_t slices, size_t row_bytes, const ImageRows& source) {
    if (!rows || !slices || !row_bytes || row_pitch != row_bytes || source.row_pitch != row_bytes ||
        source.row_bytes != row_bytes || source.rows != rows || source.slices < slices)
        return CopyImageRows(output, row_pitch, rows, slices, row_bytes, source);
    if (!ImageRegionFits(output.size(), row_pitch, row_bytes, rows, slices) ||
        !ImageRegionFits(source.bytes.size(), source.row_pitch, source.row_bytes, source.rows, source.slices))
        return false;

    // Keep writes sequential in write-combined upload memory. Both validated
    // extents are packed and use the same slice stride.
    constexpr size_t group_bytes = 512;
    const size_t size = size_t(rows) * slices * row_bytes;
    size_t at = 0;
    for (; size - at >= group_bytes; at += group_bytes)
        std::memcpy(output.data() + at, source.bytes.data() + at, group_bytes);
    if (at < size) std::memcpy(output.data() + at, source.bytes.data() + at, size - at);
    return true;
}
// Preserves the old packed-vector row partition, including missing rows/slices.
inline ImageRows PackedImageRows(std::span<const uint8_t> bytes, uint32_t pitch, uint32_t slices) {
    slices = std::max(slices, 1u);
    size_t rows = pitch ? bytes.size() / pitch / slices : 0;
    if (rows > UINT32_MAX) return {};
    return {bytes, pitch, pitch, uint32_t(rows), slices};
}
} // namespace temp_recomp
