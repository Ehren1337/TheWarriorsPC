#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <tuple>
#include <type_traits>
#include <utility>

namespace temp_recomp {

struct IndexedPackerWord {
    uint32_t source, destination;
    bool operator==(const IndexedPackerWord&) const = default;
};

struct IndexedPackerFixedRows;
using IndexedPackerRowKernel = void (*)(uint8_t*, const uint8_t*, uint32_t) noexcept;

struct IndexedPackerRows {
    uint32_t source_stride, packed_stride;
    std::span<const IndexedPackerWord> copied;
    uint32_t color_source, color_destination;
    const IndexedPackerFixedRows* fixed = nullptr;
};

struct IndexedPackerFixedRows {
    IndexedPackerRows layout;
    IndexedPackerRowKernel run;
};

namespace indexed_packer_detail {

// Validate the complete layout before retaining a compiled row writer.
// An altered or portable descriptor still uses the ordinary stores.
inline IndexedPackerRowKernel MatchFixedRows(IndexedPackerRows layout) noexcept {
    if (!layout.fixed) return nullptr;
    const auto& expected = layout.fixed->layout;
    if (layout.source_stride != expected.source_stride ||
        layout.packed_stride != expected.packed_stride ||
        layout.color_source != expected.color_source ||
        layout.color_destination != expected.color_destination ||
        !std::ranges::equal(layout.copied, expected.copied)) return nullptr;
    return layout.fixed->run;
}

inline uint32_t LoadWord(const uint8_t* source) noexcept {
    uint32_t value;
    std::memcpy(&value, source, sizeof(value));
    return value;
}

inline bool ValidRows(IndexedPackerRows layout) noexcept {
    if (!layout.packed_stride || (layout.packed_stride & 3) || (layout.source_stride & 3) ||
        layout.packed_stride > 256 || layout.source_stride < 12 ||
        layout.color_source > layout.source_stride - 12 ||
        layout.color_destination >= layout.packed_stride ||
        ((layout.color_source | layout.color_destination) & 3u) ||
        layout.copied.size() + 1 != layout.packed_stride / 4) return false;
    uint64_t destinations = uint64_t(1) << (layout.color_destination / 4);
    for (const auto& word : layout.copied) {
        if (((word.source | word.destination) & 3u) || word.source >= layout.source_stride ||
            word.destination >= layout.packed_stride) return false;
        const uint64_t bit = uint64_t(1) << (word.destination / 4);
        if (destinations & bit) return false;
        destinations |= bit;
    }
    return true;
}

struct ColorProduct {
    uint64_t significand;
    int shift;
    bool negative;
};

// Inputs are finite, bounded binary32 values. The exact 255 product fits
// the original helper's signed conversion range.
inline ColorProduct ScaleColor(uint32_t bits) noexcept {
    const int exponent = int((bits >> 23) & 255);
    const uint64_t product = ((bits & 0x7fffffu) | (exponent ? 0x800000u : 0)) * uint64_t(255);
    return {product, exponent ? 150 - exponent : 149, (bits >> 31) != 0};
}

inline uint32_t ColorByte(uint32_t bits) noexcept {
    const auto color = ScaleColor(bits);
    if (color.shift >= 64) return 0;
    // The original helper corrects its rounded result back toward zero.
    const auto magnitude = uint32_t(color.shift > 0 ? color.significand >> color.shift
                                                     : color.significand << -color.shift);
    return (color.negative ? 0u - magnitude : magnitude) & 255u;
}

inline void PackRowColor(uint8_t* destination, const uint8_t* source) noexcept {
    uint32_t color = 0xffu;
    for (unsigned lane = 0; lane != 3; ++lane)
        color = (color << 8) | ColorByte(LoadWord(source + 4 * lane));
    std::memcpy(destination, &color, 4);
}

inline void PackRow(uint8_t* destination, const uint8_t* source, IndexedPackerRows layout) noexcept {
    for (const auto& word : layout.copied)
        std::memcpy(destination + word.destination, source + word.source, 4);
    PackRowColor(destination + layout.color_destination, source + layout.color_source);
}

template<uint32_t SourceStride, uint32_t PackedStride, uint32_t ColorSource,
         uint32_t ColorDestination, const auto& Copies, size_t... Word>
inline void PackFixedRows(uint8_t* destination, const uint8_t* source, uint32_t count,
                          std::index_sequence<Word...>) noexcept {
    for (uint32_t row = 0; row < count; ++row) {
        (std::memcpy(destination + Copies[Word].destination, source + Copies[Word].source, 4), ...);
        PackRowColor(destination + ColorDestination, source + ColorSource);
        source += SourceStride;
        destination += PackedStride;
    }
}

template<uint32_t SourceStride, uint32_t PackedStride, uint32_t ColorSource,
         uint32_t ColorDestination, const auto& Copies>
void PackFixedRows(uint8_t* destination, const uint8_t* source, uint32_t count) noexcept {
    PackFixedRows<SourceStride, PackedStride, ColorSource, ColorDestination, Copies>(
        destination, source, count, std::make_index_sequence<
            std::tuple_size_v<std::remove_cvref_t<decltype(Copies)>>>{});
}

} // namespace indexed_packer_detail

// The compiler emits the same recognized word map for GPU and CPU restore.
// Static offsets let the host compiler combine adjacent stores across a row.
template<uint32_t SourceStride, uint32_t PackedStride, uint32_t ColorSource,
         uint32_t ColorDestination, const auto& Copies>
inline constexpr IndexedPackerFixedRows FixedIndexedPackerRows{
    {SourceStride, PackedStride, Copies, ColorSource, ColorDestination},
    &indexed_packer_detail::PackFixedRows<SourceStride, PackedStride, ColorSource, ColorDestination, Copies>};

} // namespace temp_recomp
