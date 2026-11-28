#pragma once
#include <algorithm>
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
    // A complete narrow mip can use fixed-width stores even when its upload
    // footprint has row padding. The validated padding remains untouched.
    if (row_bytes <= 128 && row_pitch != row_bytes && source.row_bytes == row_bytes &&
        source.rows == rows && source.slices >= slices) {
        const size_t count = size_t(rows) * slices;
        auto* destination = output.data();
        const auto* input = source.bytes.data();
        switch (row_bytes) {
        case 8: CopyFixedImageRows<8>(destination, row_pitch, input, source.row_pitch, count); return true;
        case 16: CopyFixedImageRows<16>(destination, row_pitch, input, source.row_pitch, count); return true;
        case 32: CopyFixedImageRows<32>(destination, row_pitch, input, source.row_pitch, count); return true;
        case 64: CopyFixedImageRows<64>(destination, row_pitch, input, source.row_pitch, count); return true;
        case 128: CopyFixedImageRows<128>(destination, row_pitch, input, source.row_pitch, count); return true;
        }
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
inline bool DirectTextureUploads(const char* value) {
    return !value || std::strcmp(value, "1") == 0;
}
} // namespace temp_recomp
