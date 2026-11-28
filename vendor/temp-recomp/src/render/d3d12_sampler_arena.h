// Immutable sampler pages. Each frame retains every heap it binds through its
// own GPU fence; a sampler cache/page can be shared by several frames.
#pragma once
#include "d3d12_descriptor_addresses.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <utility>
#include <vector>

namespace temp_recomp {
using D3D12SamplerOwners=std::vector<Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>>;
struct D3D12SamplerAllocation {uint32_t slot=0;bool heap_changed=false;};
inline HRESULT RetainD3D12SamplerHeap(const Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& heap,
                                    D3D12SamplerOwners& owners) {
    if (!heap) return E_INVALIDARG;
    if (owners.empty() || owners.back().Get()!=heap.Get()) owners.push_back(heap);
    return S_OK;
}
template<class Create>
HRESULT AllocateD3D12SamplerTable(uint32_t& used,uint32_t capacity,
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& active,D3D12SamplerOwners& owners,
    D3D12SamplerAllocation& output,Create create) {
    if (!active || capacity<4 || capacity>D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE || used>capacity)
        return E_INVALIDARG;
    if (capacity-used>=4) {output={used,false};used+=4;return S_OK;}
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> next;
    const HRESULT hr=create(capacity,next);
    if (FAILED(hr)) return hr;
    if (!next) return E_FAIL;
    owners.push_back(next); // All mutation below is non-throwing.
    active=std::move(next);used=4;output={0,true};return S_OK;
}
inline HRESULT CreateD3D12SamplerPage(ID3D12Device* device,uint32_t capacity,
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& output) {
    if (!device || capacity<4 || capacity>D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE) return E_INVALIDARG;
    D3D12_DESCRIPTOR_HEAP_DESC d{};d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
    d.NumDescriptors=capacity;d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    return device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&output));
}


// The native renderer owns the current heap and descriptor addresses. The
// command recorder retains its bound pages until its submission completes.
class D3D12SamplerPages {
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap_;
    D3D12DescriptorAddresses addresses_;
    uint32_t increment_ = 0;
    uint32_t capacity_ = 0;
    uint32_t overflow_capacity_ = 0;
    uint32_t used_ = 0;

public:
    D3D12SamplerPages() = default;
    D3D12SamplerPages(const D3D12SamplerPages&) = delete;
    D3D12SamplerPages& operator=(const D3D12SamplerPages&) = delete;

    HRESULT Initialize(ID3D12Device& device, uint32_t initial_capacity,
                       uint32_t overflow_capacity) {
        if (heap_) return E_UNEXPECTED;
        if (initial_capacity > overflow_capacity ||
            overflow_capacity > D3D12_MAX_SHADER_VISIBLE_SAMPLER_HEAP_SIZE)
            return E_INVALIDARG;
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> initial;
        const HRESULT status = CreateD3D12SamplerPage(&device, initial_capacity, initial);
        if (FAILED(status)) return status;
        increment_ = device.GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
        addresses_.Reset(*initial.Get(), increment_);
        heap_ = std::move(initial);
        capacity_ = initial_capacity;
        overflow_capacity_ = overflow_capacity;
        return S_OK;
    }

    HRESULT Retain(D3D12SamplerOwners& owners) const {
        return RetainD3D12SamplerHeap(heap_, owners);
    }

    HRESULT Allocate(ID3D12Device& device, D3D12SamplerOwners& owners,
                     D3D12SamplerAllocation& allocation) {
        const HRESULT status = AllocateD3D12SamplerTable(
            used_, capacity_, heap_, owners, allocation,
            [&](uint32_t, Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& output) {
                return CreateD3D12SamplerPage(&device, overflow_capacity_, output);
            });
        if (SUCCEEDED(status) && allocation.heap_changed) {
            capacity_ = overflow_capacity_;
            addresses_.Reset(*heap_.Get(), increment_);
        }
        return status;
    }

    ID3D12DescriptorHeap* Heap() const noexcept { return heap_.Get(); }
    uint32_t Increment() const noexcept { return increment_; }
    D3D12_CPU_DESCRIPTOR_HANDLE Cpu(uint32_t slot) const noexcept {
        return addresses_.Cpu(slot);
    }
    D3D12_GPU_DESCRIPTOR_HANDLE Gpu(uint32_t slot) const noexcept {
        return addresses_.Gpu(slot);
    }
};

} // namespace temp_recomp
