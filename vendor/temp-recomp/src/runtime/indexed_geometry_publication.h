#pragma once

#include "geometry_index_span.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace temp_recomp {

// The runtime proves these identities while holding the actual backing lease.
// Mapping identity alone does not establish allocation or content identity.
struct IndexedGeometryGeneration {
    uint64_t mapping = 0;
    uint64_t allocation = 0;
    uint64_t generation = 0;
    uint32_t address = 0;
    uint32_t count = 0;
    uint32_t stride = 0;
    friend bool operator==(const IndexedGeometryGeneration&, const IndexedGeometryGeneration&) = default;
};

struct IndexedGeometryAttribute {
    uint16_t offset = 0;
    uint8_t bytes = 0;
    uint8_t format = 0;
    friend bool operator==(const IndexedGeometryAttribute&, const IndexedGeometryAttribute&) = default;
};

struct IndexedGeometryLayout {
    std::array<IndexedGeometryAttribute,16> attributes{};
    bool pretransformed = false;
    friend bool operator==(const IndexedGeometryLayout&, const IndexedGeometryLayout&) = default;
};

// One immutable publication of a complete primitive. A caller must tie the
// ticket to the command it actually consumed, including across queue splits.
struct IndexedGeometryPublication {
    IndexedGeometryGeneration source;
    IndexedGeometryLayout layout;
    uint64_t command_ticket = 0;
    uint32_t primitive = 0;
    uint32_t first = 0;
    uint32_t count = 0;
};

struct IndexedGeometryDraw {
    IndexedGeometryGeneration source;
    IndexedGeometryLayout layout;
    uint64_t command_ticket = 0;
    uint32_t primitive = 0;
    uint32_t base_vertex = 0;
};

struct IndexedGeometrySelection {
    uint32_t first;
    uint32_t count;
    uint32_t last_vertex;
};

// Match a completed, decoded, 16-bit source draw against the producer's
// immutable index words. Both sides retain their preexisting storage owners.
// Callers use the original path on decline and apply carryover from last_vertex
// using the exact original attribute decoder under the draw's FP controls.
inline std::optional<IndexedGeometrySelection> MatchIndexedGeometryPublication(
    const IndexedGeometryPublication& published, std::span<const uint16_t> expected,
    const IndexedGeometryDraw& actual, std::span<const uint16_t> submitted) noexcept {
    const auto& source = published.source;
    if (!published.command_ticket || published.command_ticket != actual.command_ticket ||
        !published.primitive || published.primitive != actual.primitive || actual.base_vertex ||
        !source.mapping || !source.allocation || !source.generation || !source.count || !source.stride ||
        uint64_t(source.count)*source.stride > (uint64_t(1)<<32)-source.address ||
        source != actual.source || published.layout != actual.layout || expected.size() > UINT32_MAX ||
        submitted.size() != published.count) return {};

    bool populated = false;
    for (const auto& attr : actual.layout.attributes) {
        if (!attr.format) {
            if (attr.offset || attr.bytes) return {};
            continue;
        }
        if (!attr.bytes || uint32_t(attr.offset)+attr.bytes > source.stride) return {};
        populated = true;
    }
    const auto range = SelectGeometryIndexSpan(uint32_t(expected.size()),published.first,published.count,true);
    if (!populated || !range) return {};
    auto first = expected.subspan(range->byte_offset/sizeof(uint16_t),published.count);
    for (size_t i=0; i<first.size(); ++i)
        if (first[i] != submitted[i] || first[i] >= source.count) return {};
    return IndexedGeometrySelection{published.first,published.count,submitted.back()};
}

} // namespace temp_recomp
