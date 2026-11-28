#pragma once
// Borrowed linear upload storage. Its owner resets/retires it only after the
// actual submission fence completes. This helper never submits, waits or wraps.
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace temp_recomp {
struct D3D12UploadSlice {
    ID3D12Resource* res = nullptr;
    uint64_t off = 0;
    uint8_t* cpu = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
};

// Operations are a compile-time seam for deterministic device/map failures in
// standalone tests. Normal callers use the direct D3D12 implementation below.
struct D3D12UploadOps {
    HRESULT Create(ID3D12Device* device, uint64_t bytes, ID3D12Resource** resource) const {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = bytes;
        desc.Height = 1;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(resource));
    }
    HRESULT Map(ID3D12Resource* resource, uint8_t** cpu) const {
        return resource->Map(0, nullptr, reinterpret_cast<void**>(cpu));
    }
};

template<class Ops = D3D12UploadOps>
HRESULT CreateD3D12UploadBuffer(ID3D12Device* device, uint64_t bytes,
    Microsoft::WRL::ComPtr<ID3D12Resource>& output, uint8_t*& cpu, const Ops& ops = {}) {
    output.Reset();
    cpu = nullptr;
    if (!device || !bytes) return E_INVALIDARG;
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    HRESULT hr = ops.Create(device, bytes, resource.GetAddressOf());
    if (FAILED(hr)) return hr;
    if (!resource) return E_UNEXPECTED;
    uint8_t* mapped = nullptr;
    hr = ops.Map(resource.Get(), &mapped);
    if (FAILED(hr)) return hr;
    if (!mapped) return E_UNEXPECTED;
    output = std::move(resource);
    cpu = mapped;
    return S_OK;
}

// Success transfers a spill resource to the caller's existing fence-retirement
// list. Failure returns an empty slice and leaves the arena cursor/list intact.
// The caller must stop recording on failure; dropping a draw changes the image.
// No allocation occurs for arena hits. Alignment must fit a committed buffer's
// base alignment. Capacity/mapping must describe the supplied resource exactly.
// A supplied GPU base is borrowed from that same arena owner,and must be refreshed
// whenever its resource changes. Spill resources always query their own address.
template<class Ops = D3D12UploadOps>
HRESULT AllocateD3D12Upload(ID3D12Device* device, ID3D12Resource* arena,
    uint8_t* mapped, uint64_t capacity, uint64_t& used, uint64_t bytes,
    uint64_t alignment, std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& retired,
    D3D12UploadSlice& output, bool& spill, const Ops& ops = {},
    const D3D12_GPU_VIRTUAL_ADDRESS* arena_gpu = nullptr) {
    output = {};
    spill = false;
    constexpr uint64_t granularity = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    constexpr uint64_t max = std::numeric_limits<uint64_t>::max();
    if (!device || !arena || !mapped || used > capacity || !alignment ||
        (alignment & (alignment - 1)) || alignment > granularity || used > max - (alignment - 1))
        return E_INVALIDARG;
    const uint64_t offset = (used + alignment - 1) & ~(alignment - 1);
    if (offset <= capacity && bytes <= capacity - offset) {
        const auto address = arena_gpu ? *arena_gpu : arena->GetGPUVirtualAddress();
        if (address > max - offset) return E_INVALIDARG;
        output = {arena, offset, mapped + offset, address + offset};
        used = offset + bytes;
        return S_OK;
    }
    spill = true;
    if (!bytes || bytes > max - (granularity - 1)) return E_INVALIDARG;
    const uint64_t width = (bytes + granularity - 1) & ~(granularity - 1);
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    uint8_t* cpu = nullptr;
    const HRESULT hr = CreateD3D12UploadBuffer(device, width, resource, cpu, ops);
    if (FAILED(hr)) return hr;
    // If retaining the spill throws bad_alloc, no slice has been published and
    // the local ComPtr releases it. Already recorded uploads remain untouched.
    retired.push_back(resource);
    output = {resource.Get(), 0, cpu, resource->GetGPUVirtualAddress()};
    return S_OK;
}
} // namespace temp_recomp
