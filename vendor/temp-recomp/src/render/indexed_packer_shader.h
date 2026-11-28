#pragma once

#include "../runtime/indexed_packer_packet.h"

#include <algorithm>
#include <array>
#include <optional>
#include <string>

namespace temp_recomp {

struct IndexedPackerGpuPlan {
    uint32_t input_bytes;
    std::array<uint32_t,8> constants;
    uint32_t groups;
};

// Describe the packet written by IndexedPackerPacket and the ordinary
// single-buffer vertex/index layout. No source or output bytes are read here.
inline std::optional<IndexedPackerGpuPlan> PlanIndexedPackerGpu(
    IndexedPackerRows layout, uint32_t columns, uint32_t rows, uint32_t leading,
    uint32_t index_count, uint32_t rounding, size_t vertex_offset, size_t index_offset,
    size_t output_bytes, size_t limit) noexcept {
    constexpr uint64_t lanes=64, header=sizeof(IndexedPackerPacket::Column);
    if (!indexed_packer_detail::ValidRows(layout) || columns<2 || columns>65535 ||
        !rows || rows>lanes || rounding>3 || vertex_offset) return {};
    const uint64_t vertices=uint64_t(columns)*rows;
    const uint64_t index_bytes=uint64_t(index_count)*2;
    if (uint64_t(leading)+vertices>65536 || index_count!=uint64_t(columns-1)*rows*2) return {};
    const uint64_t prefix=uint64_t(leading)*layout.packed_stride;
    const uint64_t packed=prefix+vertices*layout.packed_stride;
    const uint64_t output_end=packed+index_bytes;
    if (packed!=index_offset || output_bytes!=((output_end+15)&~uint64_t(15)) || output_bytes>limit) return {};
    const uint64_t pad=(output_bytes-output_end)/4;
    const uint64_t indices=uint64_t(columns)*header+vertices*layout.source_stride;
    const uint64_t prefix_at=indices+index_bytes;
    const uint64_t input=prefix_at+prefix;
    if (input>limit || input>UINT32_MAX || std::max({index_bytes/4,prefix/4,pad})>uint64_t(columns)*lanes)
        return {};
    return IndexedPackerGpuPlan{uint32_t(input),{columns,rounding,uint32_t(indices),uint32_t(packed),
        uint32_t(index_bytes/4),uint32_t(prefix_at),uint32_t(prefix/4),uint32_t(pad)},columns};
}

// Rows have finite binary32 RGB values and a certified 255 coefficient.
// The corrected original conversion takes the low byte of truncation. A
// 24-bit significand times 255 fits in one DWORD, including its full product.
inline std::string IndexedPackerShader(IndexedPackerRows layout) {
    if (!indexed_packer_detail::ValidRows(layout)) return {};
    std::string source=R"hlsl(ByteAddressBuffer inputRows : register(t0);
RWByteAddressBuffer geometry : register(u0);
cbuffer DispatchArgs : register(b0) {
    uint columns, rounding, indexSource, indexDestination, indexWords, prefixSource, prefixWords, padWords;
};

uint ColorByte(uint bits) {
    uint exponent = (bits >> 23u) & 255u;
    int shift = 150 - int(exponent);
    if (shift >= 32 || shift <= -8) return 0u;
    uint scaled = ((bits & 0x7fffffu) | 0x800000u) * 255u;
    uint magnitude = shift >= 0 ? scaled >> uint(shift) : scaled << uint(-shift);
    return ((bits >> 31u) ? 0u - magnitude : magnitude) & 255u;
}

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID) {
    if (group.x >= columns) return;
    uint i = group.x * 64u + lane.x;
    if (i < prefixWords) geometry.Store(i * 4u, inputRows.Load(prefixSource + i * 4u));
    if (i < indexWords) geometry.Store(indexDestination + i * 4u, inputRows.Load(indexSource + i * 4u));
    if (i < padWords) geometry.Store(indexDestination + (indexWords + i) * 4u, 0u);
    uint4 column = inputRows.Load4(group.x * 32u);
    if (lane.x >= column.z) return;
)hlsl";
    source+="    uint row = column.x + lane.x * "+std::to_string(layout.source_stride)+"u;\n";
    source+="    uint outRow = column.w + lane.x * "+std::to_string(layout.packed_stride)+"u;\n";
    for (const auto& word : layout.copied) {
        source+="    geometry.Store(outRow + "+std::to_string(word.destination)+
                "u, inputRows.Load(row + "+std::to_string(word.source)+"u));\n";
    }
    source+="    uint3 rgb = inputRows.Load3(row + "+std::to_string(layout.color_source)+"u);\n";
    source+="    geometry.Store(outRow + "+std::to_string(layout.color_destination)+
            "u, 0xff000000u | (ColorByte(rgb.x) << 16u) | (ColorByte(rgb.y) << 8u) | ColorByte(rgb.z));\n}\n";
    return source;
}

} // namespace temp_recomp
