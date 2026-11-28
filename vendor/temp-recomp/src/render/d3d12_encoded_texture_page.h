#pragma once

#include "d3d12_resource_transitions.h"

#include <d3d12.h>
#include <cstdint>
#include <utility>
#include <wrl/client.h>

namespace temp_recomp {

// One append-only raw SRV buffer. Commands and consumers use the same ordered
// queue. The caller holds staging slices through the copy's fence and retains
// the page through the last use of each published range.
class D3D12EncodedTexturePage {
    Microsoft::WRL::ComPtr<ID3D12Resource> buffer_;
    D3D12_GPU_VIRTUAL_ADDRESS base_ = 0;
    uint64_t capacity_ = 0;
    uint64_t used_ = 0;

public:
    D3D12EncodedTexturePage() = default;
    D3D12EncodedTexturePage(const D3D12EncodedTexturePage&) = delete;
    D3D12EncodedTexturePage& operator=(const D3D12EncodedTexturePage&) = delete;

    // Preserve the number of equal-sized records in a page while removing
    // whole placement-alignment units that could never fit another record.
    static constexpr uint64_t PackedCapacity(uint64_t capacity, uint64_t record_bytes) noexcept {
        constexpr auto alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        if (!record_bytes || record_bytes > capacity || capacity % alignment) return capacity;
        const auto occupied = capacity - capacity % record_bytes;
        return occupied + (alignment - occupied % alignment) % alignment;
    }

    HRESULT Initialize(ID3D12Device& device, uint64_t capacity) noexcept {
        if (buffer_ || !capacity || capacity % D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)
            return E_INVALIDARG;
        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = capacity;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Microsoft::WRL::ComPtr<ID3D12Resource> created;
        const auto status = device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&created));
        if (FAILED(status)) return status;
        if (!created) return E_UNEXPECTED;
        const auto base = created->GetGPUVirtualAddress();
        if (!base || base > UINT64_MAX - capacity) return E_UNEXPECTED;
        buffer_ = std::move(created);
        base_ = base;
        capacity_ = capacity;
        return S_OK;
    }

    HRESULT Append(ID3D12GraphicsCommandList& list, ID3D12Resource& staging, uint64_t offset,
                   uint64_t bytes, D3D12_GPU_VIRTUAL_ADDRESS& address) noexcept {
        address = 0;
        if (!buffer_ || &staging == buffer_.Get() || !bytes || (bytes | offset) % 4)
            return E_INVALIDARG;
        const auto source = staging.GetDesc();
        if (source.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
            offset > source.Width || bytes > source.Width - offset) return E_INVALIDARG;
        if (bytes > capacity_ - used_) return S_FALSE;
        constexpr auto readable = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        constexpr auto destination = D3D12_RESOURCE_STATE_COPY_DEST;
        auto transition = D3D12ResourceTransitionBarrier(buffer_.Get(), readable, destination);
        list.ResourceBarrier(1, &transition);
        list.CopyBufferRegion(buffer_.Get(), used_, &staging, offset, bytes);
        transition = D3D12ResourceTransitionBarrier(buffer_.Get(), destination, readable);
        list.ResourceBarrier(1, &transition);
        address = base_ + used_;
        used_ += bytes;
        return S_OK;
    }

    ID3D12Resource* Resource() const noexcept { return buffer_.Get(); }
    uint64_t Used() const noexcept { return used_; }
    uint64_t Capacity() const noexcept { return capacity_; }
};

} // namespace temp_recomp
