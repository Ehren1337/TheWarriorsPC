#pragma once

#include "indexed_geometry_publication.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

namespace temp_recomp {

// The caller validates one canonical bank allocation and holds the guest and
// host writer exclusions for this bounded read. Compare the original dense
// assembly's complete source interval, including any unused rows it spans.
inline bool MatchIndexedCanonicalRows(const IndexedGeometryGeneration& source,
    uint32_t minimum, uint32_t maximum, std::span<const uint8_t> live,
    std::span<const uint8_t> captured) noexcept {
    if (!source.stride || minimum > maximum || maximum >= source.count) return false;
    const uint64_t bytes = uint64_t(source.count) * source.stride;
    if (bytes != live.size() || bytes != captured.size()) return false;
    const size_t begin = size_t(minimum) * source.stride;
    const size_t length = size_t(uint64_t(maximum - minimum + 1) * source.stride);
    return std::memcmp(live.data() + begin, captured.data() + begin, length) == 0;
}

struct IndexedSourceAttributeSpan {
    uint32_t physical=0,stride=0,validated_bytes=0;
    uint8_t bytes=0,format=0;
};

// The actual frontend has already checked mappings, resource headers and
// dependencies. Its validation span can extend past the final attribute's
// bytes. Only the fields actually consumed must fit the produced row extent.
inline std::optional<IndexedGeometryLayout> DescribeIndexedSourceRows(
    const IndexedGeometryGeneration& source,
    const std::array<IndexedSourceAttributeSpan,16>& spans,
    uint32_t minimum,uint32_t maximum,uint16_t constants,bool pretransformed) noexcept {
    if (!source.mapping || !source.allocation || !source.generation || !source.stride ||
        minimum>maximum || maximum>=source.count || constants ||
        uint64_t(source.count)*source.stride>(uint64_t(1)<<32)-source.address) return {};

    IndexedGeometryLayout layout;
    layout.pretransformed=pretransformed;
    bool present=false;
    for (unsigned slot=0;slot<spans.size();++slot) {
        const auto& s=spans[slot];
        if (!s.stride) {
            if (s.format || s.bytes || s.physical || s.validated_bytes) return {};
            continue;
        }
        if (!s.format || !s.bytes || s.stride!=source.stride || s.physical<source.address)
            return {};
        const uint32_t offset=s.physical-source.address;
        if (offset>UINT16_MAX || uint64_t(offset)+s.bytes>source.stride ||
            uint64_t(maximum-minimum)*s.stride+s.bytes>s.validated_bytes) return {};
        layout.attributes[slot]={uint16_t(offset),s.bytes,s.format};
        present=true;
    }
    return present?std::optional(layout):std::nullopt;
}

// An immutable CPU sample produced with the GPU generation. The full
// publication and exact submitted indices are checked before this function.
// Keep the same attribute decoder and process slots in their original order.
struct IndexedSourceSample {
    IndexedGeometryGeneration source;
    uint32_t vertex;
    std::span<const uint8_t> row;
};

template<class Decode>
bool DecodeIndexedSourceSample(const IndexedGeometryDraw& draw,
                               const IndexedGeometrySelection& selected,
                               const IndexedSourceSample& sample,Decode&& decode) {
    if (sample.source!=draw.source || !draw.source.stride ||
        sample.vertex!=selected.last_vertex || sample.vertex>=sample.source.count ||
        sample.row.size()!=sample.source.stride) return false;
    for (const auto& attr:draw.layout.attributes) {
        if ((!attr.format && (attr.bytes || attr.offset)) ||
            (attr.format && (!attr.bytes || uint32_t(attr.offset)+attr.bytes>sample.row.size()))) return false;
    }
    for (unsigned slot=0;slot<draw.layout.attributes.size();++slot) {
        const auto& attr=draw.layout.attributes[slot];
        if (attr.format) decode(slot,attr.format,sample.row.subspan(attr.offset,attr.bytes));
    }
    return true;
}

} // namespace temp_recomp
