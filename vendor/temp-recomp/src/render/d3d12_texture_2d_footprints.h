#pragma once
#include "d3d12_texture_transfer.h"
#include <algorithm>
#include <bit>
#include <cstdint>

namespace temp_recomp {

// A validated, single-plane 2D texture shape. Other resource descriptions
// still use the native device query.
struct Texture2DFootprints {
    uint32_t width;
    uint32_t height;
    uint32_t levels;
    uint32_t subresources;
    DXGI_FORMAT format;
    uint32_t block;
    uint32_t bytes_per_block;

    static Texture2DFootprints Describe(const D3D12_RESOURCE_DESC& desc) noexcept {
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            desc.Layout != D3D12_TEXTURE_LAYOUT_UNKNOWN || desc.Flags != D3D12_RESOURCE_FLAG_NONE ||
            (desc.Alignment && desc.Alignment != D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT &&
                desc.Alignment != D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT) ||
            desc.SampleDesc.Count != 1 || desc.SampleDesc.Quality ||
            !desc.Width || desc.Width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            !desc.Height || desc.Height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            !desc.MipLevels || desc.MipLevels > std::bit_width(std::max(uint32_t(desc.Width), desc.Height)) ||
            !desc.DepthOrArraySize || desc.DepthOrArraySize > D3D12_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION)
            return {};

        uint32_t block = 1;
        uint32_t bytes;
        switch (desc.Format) {
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_R32_FLOAT:
            bytes = 4;
            break;
        case DXGI_FORMAT_R16_UNORM:
            bytes = 2;
            break;
        case DXGI_FORMAT_BC1_UNORM:
            bytes = 8;
            block = 4;
            break;
        case DXGI_FORMAT_BC2_UNORM:
        case DXGI_FORMAT_BC3_UNORM:
            bytes = 16;
            block = 4;
            break;
        default:
            return {};
        }
        if ((desc.Width | desc.Height) & (block - 1)) return {};
        return {uint32_t(desc.Width), desc.Height, desc.MipLevels,
                uint32_t(desc.MipLevels) * desc.DepthOrArraySize, desc.Format, block, bytes};
    }

    explicit operator bool() const noexcept { return subresources != 0; }

    struct Level {
        D3D12_SUBRESOURCE_FOOTPRINT footprint;
        uint32_t rows;
        uint32_t row_bytes;
        uint32_t bytes;
    };

    // The caller checks subresource against subresources before calling.
    Level At(uint32_t subresource) const noexcept {
        const auto mip = subresource < levels ? subresource : subresource % levels;
        const auto mip_width = Align(std::max(width >> mip, 1u), block);
        const auto mip_height = Align(std::max(height >> mip, 1u), block);
        const auto rows = mip_height / block;
        const auto row_bytes = mip_width / block * bytes_per_block;
        const auto pitch = Align(row_bytes, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        return {{format, mip_width, mip_height, 1, pitch}, rows, row_bytes, (rows - 1) * pitch + row_bytes};
    }

    static constexpr uint32_t Align(uint32_t value, uint32_t alignment) noexcept {
        return (value + alignment - 1) & ~(alignment - 1);
    }
};
// Use only with the description from an already-created resource.
inline D3D12TextureTransfer QueryTextureUpload2D(ID3D12Device& device, const D3D12_RESOURCE_DESC& desc, UINT subresource) {
    const auto shape = Texture2DFootprints::Describe(desc);
    if (!shape || subresource >= shape.subresources)
        return D3D12TextureTransfer::Query(device, desc, subresource);
    const auto level = shape.At(subresource);
    return {{0, level.footprint}, level.rows, level.row_bytes, level.bytes};
}

inline bool PrepareTextureUploadLayout2D(ID3D12Device* device, const D3D12_RESOURCE_DESC& desc, unsigned count, TextureUploadLayout& layout) {
    const auto shape = Texture2DFootprints::Describe(desc);
    if (!device || !shape || !count || count > layout.MaxSubresources || count > shape.subresources)
        return PrepareTextureUploadLayout(device, desc, count, layout);

    uint64_t offset = 0;
    for (unsigned i = 0; i < count; ++i) {
        const auto level = shape.At(i);
        layout.footprints[i] = {offset, level.footprint};
        layout.rows[i] = level.rows;
        layout.row_bytes[i] = level.row_bytes;
        offset += level.bytes;
        if (i + 1 < count) {
            constexpr uint64_t mask = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT - 1;
            offset = (offset + mask) & ~mask;
        }
    }
    layout.count = count;
    layout.bytes = offset;
    return true;
}

} // namespace temp_recomp

