#pragma once

// Carries forward the exact snapshot transfer from the bundled XboxXBERecomp
// integration under MIT. See vendor/licenses/XboxXBERecomp/LICENSE for its notice.
#include "d3d12_readback_mapping.h"
#include "d3d12_texture_transfer.h"
#include "target_snapshot.h"

#include <string>

namespace temp_recomp {

inline DXGI_FORMAT D3D12SnapshotFormat(TargetDataFormat format) {
    switch (format) {
    case TargetDataFormat::Bgra8: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case TargetDataFormat::Rgba16Float: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case TargetDataFormat::Rgba32Float: return DXGI_FORMAT_R32G32B32A32_FLOAT;
    case TargetDataFormat::Depth24Stencil8: return DXGI_FORMAT_R24G8_TYPELESS;
    case TargetDataFormat::Depth32Float: return DXGI_FORMAT_R32_TYPELESS;
    case TargetDataFormat::Depth32FloatStencil8: return DXGI_FORMAT_R32G8X24_TYPELESS;
    }
    throw std::invalid_argument("Unsupported target snapshot format");
}

inline TargetDataFormat D3D12SnapshotFormat(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_B8G8R8A8_UNORM: return TargetDataFormat::Bgra8;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: return TargetDataFormat::Rgba16Float;
    case DXGI_FORMAT_R32G32B32A32_FLOAT: return TargetDataFormat::Rgba32Float;
    case DXGI_FORMAT_R24G8_TYPELESS: return TargetDataFormat::Depth24Stencil8;
    case DXGI_FORMAT_R32_TYPELESS: return TargetDataFormat::Depth32Float;
    case DXGI_FORMAT_R32G8X24_TYPELESS: return TargetDataFormat::Depth32FloatStencil8;
    default: throw std::invalid_argument("Unsupported exact target resource format");
    }
}

// Exact full-subresource copies. The renderer supplies the resource states,
// frame retention, and successful GPU wait before completing a readback.
class D3D12TargetTransfer {
    TargetSnapshotDescription description_;
    std::array<D3D12TextureTransfer, 2> planes_{};
    UINT count_ = 0;
    size_t retained_limit_;

public:
    D3D12TargetTransfer(ID3D12Device& device, const D3D12_RESOURCE_DESC& resource,
                        const TargetSnapshotDescription& description, size_t retained_limit,
                        size_t staging_limit)
        : description_(description), retained_limit_(retained_limit) {
        const auto sizes = TargetSnapshot::PlaneBytes(description);
        if (sizes[0] > retained_limit || sizes[1] > retained_limit - sizes[0])
            throw std::length_error("Target snapshot retained byte limit");
        if (resource.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            resource.Width != description.width || resource.Height != description.height ||
            resource.DepthOrArraySize != 1 || resource.MipLevels != 1 || resource.SampleDesc.Count != 1 ||
            resource.Format != D3D12SnapshotFormat(description.format))
            throw std::invalid_argument("Unsupported exact target resource shape");

        count_ = sizes[1] ? 2 : 1;
        D3D12_FEATURE_DATA_FORMAT_INFO info{resource.Format};
        if (FAILED(device.CheckFeatureSupport(D3D12_FEATURE_FORMAT_INFO, &info, sizeof(info))) ||
            info.PlaneCount != count_)
            throw std::runtime_error("Unsupported exact target plane count");

        std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 2> footprints{};
        std::array<UINT, 2> rows{};
        std::array<UINT64, 2> row_bytes{};
        UINT64 bytes = 0;
        device.GetCopyableFootprints(&resource, 0, count_, 0, footprints.data(), rows.data(), row_bytes.data(), &bytes);
        if (!bytes || bytes == UINT64_MAX || bytes > staging_limit)
            throw std::length_error("Target snapshot staging byte limit");
        for (UINT p = 0; p < count_; ++p) {
            const auto& fp = footprints[p];
            const auto expected = count_ == 2 ? (p ? DXGI_FORMAT_R8_TYPELESS : DXGI_FORMAT_R32_TYPELESS)
                                             : resource.Format;
            if (fp.Footprint.Format != expected || fp.Footprint.Width != description.width ||
                fp.Footprint.Height != description.height || fp.Footprint.Depth != 1 ||
                rows[p] != description.height || row_bytes[p] != sizes[p] / description.height ||
                fp.Offset > bytes || !ImageRegionFits(size_t(bytes - fp.Offset), fp.Footprint.RowPitch,
                                                     size_t(row_bytes[p]), rows[p], 1)) {
                throw std::runtime_error("Unsupported exact target copy-plane layout for plane " + std::to_string(p) +
                    ", resource format " + std::to_string(resource.Format) + ", copy format " +
                    std::to_string(fp.Footprint.Format) + " (expected " + std::to_string(expected) +
                    "), row bytes " + std::to_string(row_bytes[p]) + " (expected " +
                    std::to_string(sizes[p] / description.height) + ")");
            }
            planes_[p] = {fp, rows[p], UINT(row_bytes[p]), size_t(bytes)};
        }
    }

    size_t Bytes() const noexcept { return planes_[0].bytes; }
    const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& FirstFootprint() const noexcept { return planes_[0].placed; }

    D3D12ReadbackBuffer AllocateReadback(ID3D12Device& device) const {
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = Bytes();
        desc.Height = 1;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        D3D12ReadbackBuffer buffer;
        if (FAILED(device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer))) || !buffer)
            throw std::runtime_error("Exact target readback allocation failed");
        return buffer;
    }

    void RecordReadback(ID3D12GraphicsCommandList& list, ID3D12Resource& texture, ID3D12Resource& readback) const {
        for (UINT p = 0; p < count_; ++p) planes_[p].RecordReadback(list, &texture, p, &readback);
    }

    std::shared_ptr<const TargetSnapshot> ReadCompleted(D3D12ReadbackBuffer readback) const {
        D3D12ReadbackMapping mapping;
        if (FAILED(mapping.MapCompleted(std::move(readback), Bytes(), 0, nullptr)))
            throw std::runtime_error("Exact target readback map failed");
        std::array<std::vector<uint8_t>, 2> packed;
        for (UINT p = 0; p < count_; ++p) {
            const auto& plane = planes_[p];
            packed[p].resize(size_t(plane.row_bytes) * plane.rows);
            const ImageRows source{mapping.bytes.subspan(size_t(plane.placed.Offset)),
                                   plane.placed.Footprint.RowPitch, plane.row_bytes, plane.rows, 1};
            if (!CopyImageRows(packed[p], plane.row_bytes, plane.rows, 1, plane.row_bytes, source))
                throw std::runtime_error("Invalid exact target readback footprint");
        }
        return std::make_shared<const TargetSnapshot>(description_, std::move(packed), retained_limit_);
    }

    void Stage(std::span<uint8_t> upload, const TargetSnapshot& snapshot) const {
        if (upload.size() < Bytes() || snapshot.Description() != description_)
            throw std::invalid_argument("Exact target upload layout differs");
        for (UINT p = 0; p < count_; ++p) {
            const auto& plane = planes_[p];
            const ImageRows source{snapshot.Plane(p), plane.row_bytes, plane.row_bytes, plane.rows, 1};
            if (!plane.Stage(upload.subspan(size_t(plane.placed.Offset)), source))
                throw std::runtime_error("Invalid exact target upload footprint");
        }
    }

    void RecordUpload(ID3D12GraphicsCommandList& list, ID3D12Resource& texture, ID3D12Resource& upload,
                      uint64_t offset) const {
        for (UINT p = 0; p < count_; ++p)
            planes_[p].RecordUpload(list, &texture, p, &upload, offset + planes_[p].placed.Offset);
    }
};
} // namespace temp_recomp
