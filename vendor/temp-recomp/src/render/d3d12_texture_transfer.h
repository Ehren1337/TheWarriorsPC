#pragma once
// Texture transfer code adapted from the bundled XboxXBERecomp D3D12 runtime.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "d3d12_texture_upload_layout.h"
#include "image_rows.h"
#include "packed_palette_readback.h"
#include <wrl/client.h>
#include <utility>
#include <vector>

namespace temp_recomp {

inline bool SupportsUnrestrictedTextureCopies(ID3D12Device& device) noexcept {
    D3D12_FEATURE_DATA_D3D12_OPTIONS13 options{};
    return SUCCEEDED(device.CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS13, &options, sizeof(options))) &&
           options.UnrestrictedBufferTextureCopyPitchSupported;
}

inline bool UseGroupedTextureUploadWrites(ID3D12Device& device) noexcept {
    return device.GetNodeCount() == 1 &&
           device.GetCustomHeapProperties(0, D3D12_HEAP_TYPE_UPLOAD).CPUPageProperty ==
               D3D12_CPU_PAGE_PROPERTY_WRITE_COMBINE;
}

// One subresource transfer. The caller owns resource states, submission and
// fence retention. Packed readback is valid only after the recorded copy completes.
struct D3D12TextureTransfer {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT placed{};
    UINT rows = 0;
    UINT row_bytes = 0;
    size_t bytes = 0;

    explicit operator bool() const noexcept { return bytes != 0; }

    static D3D12TextureTransfer Query(ID3D12Device& device,
        const D3D12_RESOURCE_DESC& desc, UINT subresource) {
        D3D12TextureTransfer transfer;
        UINT64 row_bytes = 0;
        UINT64 total = 0;
        device.GetCopyableFootprints(&desc, subresource, 1, 0,
            &transfer.placed, &transfer.rows, &row_bytes, &total);
        const auto& fp = transfer.placed;
        if (!total || total == UINT64_MAX || total > SIZE_MAX ||
            row_bytes > UINT32_MAX || !transfer.rows || !fp.Footprint.Depth ||
            fp.Offset >= total || !ImageRegionFits(size_t(total - fp.Offset),
                fp.Footprint.RowPitch, size_t(row_bytes), transfer.rows, fp.Footprint.Depth))
            return {};
        transfer.row_bytes = UINT(row_bytes);
        transfer.bytes = size_t(total);
        return transfer;
    }

    // The batch plan has already checked every footprint and byte extent.
    // Each upload still gets its own allocation after reading the source level.
    static D3D12TextureTransfer FromUploadLayout(const TextureUploadLayout& layout, UINT subresource) {
        if (subresource >= layout.count || subresource >= TextureUploadLayout::MaxSubresources) return {};
        auto fp = layout.footprints[subresource];
        const auto rows = layout.rows[subresource];
        const auto row_bytes = layout.row_bytes[subresource];
        const uint64_t bytes = (uint64_t(rows) * fp.Footprint.Depth - 1) * fp.Footprint.RowPitch + row_bytes;
        if (bytes > SIZE_MAX) return {};
        fp.Offset = 0;
        return {fp, rows, UINT(row_bytes), size_t(bytes)};
    }

    // The device must support unrestricted copies. Keep the API's subresource
    // dimensions and use the format's texel or compressed block alignment.
    UINT TightenUpload() noexcept {
        if (!*this) return D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;

        UINT unit;
        switch (placed.Footprint.Format) {
        case DXGI_FORMAT_R16_UNORM: unit = 2; break;
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R32_FLOAT: unit = 4; break;
        case DXGI_FORMAT_BC1_UNORM: unit = 8; break;
        case DXGI_FORMAT_BC2_UNORM:
        case DXGI_FORMAT_BC3_UNORM: unit = 16; break;
        default: return D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        }
        if (row_bytes % unit) return D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        // Both constructors validate the original footprint. Removing row
        // padding can only decrease its size.
        placed.Footprint.RowPitch = row_bytes;
        bytes = size_t(row_bytes) * rows * placed.Footprint.Depth;
        return unit;
    }

    bool Stage(std::span<uint8_t> upload, const ImageRows& source) const {
        return *this && CopyImageRows(upload, placed.Footprint.RowPitch, rows,
            placed.Footprint.Depth, row_bytes, source);
    }

    void RecordUpload(ID3D12GraphicsCommandList& list, ID3D12Resource* texture,
        UINT subresource, ID3D12Resource* upload, uint64_t offset) const {
        D3D12_TEXTURE_COPY_LOCATION dst{texture, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        dst.SubresourceIndex = subresource;
        D3D12_TEXTURE_COPY_LOCATION src{upload, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        src.PlacedFootprint = placed;
        src.PlacedFootprint.Offset = offset;
        list.CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    HRESULT CreateReadback(ID3D12Device& device, Microsoft::WRL::ComPtr<ID3D12Resource>& output) const {
        if (!*this || output) return E_INVALIDARG;
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = 1;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        const auto result = device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
        if (FAILED(result)) return result;
        if (!readback) return E_UNEXPECTED;
        output = std::move(readback);
        return result;
    }

    void RecordReadback(ID3D12GraphicsCommandList& list, ID3D12Resource* texture,
        UINT subresource, ID3D12Resource* readback) const {
        D3D12_TEXTURE_COPY_LOCATION dst{readback, D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        dst.PlacedFootprint = placed;
        D3D12_TEXTURE_COPY_LOCATION src{texture, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        src.SubresourceIndex = subresource;
        list.CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    ImageRows ReadPacked(ID3D12Resource& readback, std::vector<uint8_t>& out,
                         const PaletteChannels* palette = nullptr, bool rgba_to_bgra = false) const {
        const auto depth = placed.Footprint.Depth;
        const size_t offset = size_t(placed.Offset);
        const D3D12_RANGE range{offset, bytes};
        const D3D12_RANGE written{0, 0};
        void* data = nullptr;
        if (FAILED(readback.Map(0, &range, &data)))
            throw std::runtime_error("Native image readback mapping failed");
        ImageRows result;
        try {
            if (!data) throw std::runtime_error("Native image readback mapping is empty");
            const ImageRows source{{static_cast<const uint8_t*>(data) + offset, bytes - offset},
                placed.Footprint.RowPitch, row_bytes, rows, depth};
            if (palette) {
                result = ReadCompactPaletteRows(source, *palette, out);
            } else {
                out.resize(size_t(row_bytes) * rows * depth);
                const bool copied = rgba_to_bgra ? CopyRgbaReadbackToBgra(out, source)
                    : CopyImageRows(out, row_bytes, rows, depth, row_bytes, source);
                if (!copied)
                    throw std::runtime_error("Invalid native image readback footprint");
                result = {out, row_bytes, row_bytes, rows, depth};
            }
        } catch (...) {
            readback.Unmap(0, &written);
            throw;
        }
        readback.Unmap(0, &written);
        return result;
    }
};

inline bool StageD3D12TextureUpload(const D3D12TextureTransfer& transfer, std::span<uint8_t> upload,
                                    const ImageRows& source, bool group_packed) {
    if (!group_packed) return transfer.Stage(upload, source);
    return transfer && CopyImageRowsToUpload(upload, transfer.placed.Footprint.RowPitch, transfer.rows,
        transfer.placed.Footprint.Depth, transfer.row_bytes, source);
}

} // namespace temp_recomp
