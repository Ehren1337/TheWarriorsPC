// Borrowed primary region and fence-owned overflow pages for shader views.
// The caller retires owned_spills only after its real GPU completion fence.
#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <vector>

namespace temp_recomp {
struct D3D12SrvCursor { uint32_t used=0, capacity=0, base=0; };
struct D3D12SrvAllocation { uint32_t slot=0; bool heap_changed=false; };

template<class Create>
HRESULT AllocateD3D12SrvSlots(D3D12SrvCursor& cursor,
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& active,
    std::vector<Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>>& owned_spills,
    uint32_t count, uint32_t spill_capacity, D3D12SrvAllocation& output, Create create) {
    constexpr uint32_t limit=D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
    if (!active || !count || count>limit || !cursor.capacity || cursor.capacity>limit ||
        cursor.used>cursor.capacity || cursor.base>UINT32_MAX-cursor.capacity ||
        !spill_capacity || spill_capacity>limit) return E_INVALIDARG;
    if (count<=cursor.capacity-cursor.used) {
        output={cursor.base+cursor.used,false};cursor.used+=count;return S_OK;
    }
    const uint32_t capacity=count>spill_capacity?count:spill_capacity;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> next;
    const HRESULT hr=create(capacity,next);
    if (FAILED(hr)) return hr; // Previous pages, cursor and output stay intact.
    if (!next) return E_FAIL;
    // Retain every page through the caller's fence, including pages no longer
    // bound. Do not overwrite descriptors or reset uploads/command-list state.
    owned_spills.push_back(next);
    active=std::move(next);cursor={count,capacity,0};output={0,true};return S_OK;
}
inline HRESULT CreateD3D12SrvPage(ID3D12Device* device,uint32_t count,
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& result) {
    if (!device) return E_INVALIDARG;
    D3D12_DESCRIPTOR_HEAP_DESC d{};
    d.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;d.NumDescriptors=count;
    d.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    return device->CreateDescriptorHeap(&d,IID_PPV_ARGS(&result));
}
} // namespace temp_recomp
