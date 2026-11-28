#pragma once

#include <dxgiformat.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <bit>
#include <cstring>

namespace temp_recomp {

inline unsigned VertexElementWidth(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R8_UNORM: return 1;
    case DXGI_FORMAT_R8G8_UNORM:
    case DXGI_FORMAT_R16_SINT:
    case DXGI_FORMAT_R16_SNORM: return 2;
    case DXGI_FORMAT_R16G16_SNORM:
    case DXGI_FORMAT_R16G16_SINT:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_UINT:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM: return 4;
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R16G16B16A16_SINT: return 8;
    case DXGI_FORMAT_R32G32B32_FLOAT: return 12;
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
    default: return 0;
    }
}

// Keep each IA element at its existing byte offset. Only the unused
// suffix of a vertex row can leave the uploaded stream.
template<class Mesh>
inline std::array<uint16_t, 16> VertexStreamPrefixes(const Mesh& mesh) noexcept {
    std::array<uint16_t, 16> extents{};
    if (!mesh.buffer_count || mesh.buffer_count > extents.size()) return extents;
    for (unsigned mask = mesh.regs; mask; mask &= mask - 1) {
        const auto& e = mesh.elements[std::countr_zero(mask)];
        if (e.buffer >= mesh.buffer_count) return {};
        const unsigned width = VertexElementWidth(DXGI_FORMAT(e.format));
        const unsigned extent = unsigned(e.offset) + width;
        if (!width || extent > UINT16_MAX) return {};
        extents[e.buffer] = std::max(extents[e.buffer], static_cast<uint16_t>(extent));
    }
    return extents;
}

// The renderer invalidates this whenever the exact input-layout key changes.
class VertexStreamPrefixReuse {
    std::array<uint16_t, 16> prefixes_{};
    uint32_t streams_ = 0;

public:
    void Invalidate() noexcept { streams_ = 0; }
    bool Matches(uint32_t streams) const noexcept { return streams_ && streams_ == streams; }

    template<class Mesh>
    const std::array<uint16_t, 16>& Get(const Mesh& mesh) noexcept {
        if (!Matches(mesh.buffer_count)) {
            prefixes_ = VertexStreamPrefixes(mesh);
            streams_ = mesh.buffer_count;
        }
        return prefixes_;
    }
};

template<unsigned Width>
inline void CopyVertexRows(uint8_t* destination, const uint8_t* source, uint32_t stride,
                           uint32_t count) noexcept {
    for (uint32_t row = 0; row < count; ++row) {
        std::memcpy(destination, source, Width);
        destination += Width;
        // Keep pointer arithmetic within the source extent even after the last row.
        source += stride;
    }
}

template<class Buffer>
inline bool CanCompactVertexStream(const Buffer& buffer, uint32_t vertices,
                                    unsigned extent) noexcept {
    return (extent == 4 || extent == 8 || extent == 12 || extent == 16) &&
        buffer.src && extent < buffer.stride && vertices && uint64_t(buffer.stride) * vertices == buffer.bytes;
}

template<class Buffer>
inline void CopyVertexStreamPrefix(uint8_t* destination, const Buffer& buffer,
                                   uint32_t vertices, unsigned extent) noexcept {
    switch (extent) {
    case 4: CopyVertexRows<4>(destination, buffer.src, buffer.stride, vertices); break;
    case 8: CopyVertexRows<8>(destination, buffer.src, buffer.stride, vertices); break;
    case 12: CopyVertexRows<12>(destination, buffer.src, buffer.stride, vertices); break;
    case 16: CopyVertexRows<16>(destination, buffer.src, buffer.stride, vertices); break;
    }
}

} // namespace temp_recomp
