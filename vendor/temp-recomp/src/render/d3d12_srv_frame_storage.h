// Native per-frame SRV storage. The caller supplies its actual completed fence
// and the last submitted fence for this frame's allocator/descriptor epoch.
#pragma once
#include "d3d12_srv_arena.h"
#include <cstdint>
#include <utility>

namespace temp_recomp {
class D3D12SrvFrameStorage {
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> primary_;
    uint32_t initial_=2048,maximum_=32768,capacity_=0,demand_=0;
    uint32_t base_ = 0;
    uint64_t creates_=0,growth_failures_=0,epochs_=0;
    uint32_t NextCapacity()const noexcept {
        if (capacity_ && capacity_ >= demand_) return capacity_;
        uint32_t next = capacity_ > initial_ ? capacity_ : initial_;
        while(next<demand_&&next<maximum_)
            next=next>maximum_/2?maximum_:next*2;
        return next;
    }
public:
    explicit D3D12SrvFrameStorage(uint32_t initial=2048,uint32_t maximum=32768)noexcept
        :initial_(initial),maximum_(maximum){}
    D3D12SrvFrameStorage(const D3D12SrvFrameStorage&)=delete;
    D3D12SrvFrameStorage&operator=(const D3D12SrvFrameStorage&)=delete;
    D3D12SrvFrameStorage(D3D12SrvFrameStorage&&)=default;
    D3D12SrvFrameStorage&operator=(D3D12SrvFrameStorage&&)=default;

    // Choose a disjoint slice of this device's shader-visible heap before
    // the first epoch. This slot retains the heap until its own fence permits
    // growing to a private page. Other slots can keep using their slices.
    HRESULT SetInitialRegion(const Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& heap,
                             uint32_t base, uint32_t count) noexcept {
        if (primary_ || epochs_) return E_UNEXPECTED;
        if (!heap || !count || count > initial_ || count > maximum_) return E_INVALIDARG;
        const auto desc = heap->GetDesc();
        if (desc.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
            !(desc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) ||
            base > desc.NumDescriptors || count > desc.NumDescriptors - base) return E_INVALIDARG;
        primary_ = heap;
        base_ = base;
        capacity_ = count;
        return S_OK;
    }

    // Busy/device-removed epochs publish no reset or replacement. Growth is
    // attempted only after the old GPU epoch completes. Failed optional growth
    // retains the real previous primary and normal overflow-page behavior.
    // No descriptors are copied: this starts a new epoch,whose callers already
    // invalidate table/binding caches and write descriptors before using them.
    template<class Create>
    HRESULT Begin(uint64_t completed,uint64_t required,D3D12SrvCursor& cursor,
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& active,
        std::vector<Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>>& spills,Create create) {
        constexpr uint32_t limit=D3D12_MAX_SHADER_VISIBLE_DESCRIPTOR_HEAP_SIZE_TIER_1;
        if(!initial_||initial_>maximum_||maximum_>limit)return E_INVALIDARG;
        if(completed==UINT64_MAX)return DXGI_ERROR_DEVICE_REMOVED;
        if(completed<required)return DXGI_ERROR_WAS_STILL_DRAWING;
        if(!primary_&&!spills.empty())return E_INVALIDARG;
        const uint32_t wanted=NextCapacity();
        if(wanted>capacity_){
            Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> next;
            auto hr=create(wanted,next);
            if(SUCCEEDED(hr)){
                if(!next)hr=E_FAIL;
                else{
                    const auto desc=next->GetDesc();
                    if(desc.Type!=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV||
                       desc.NumDescriptors!=wanted||
                       !(desc.Flags&D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE))hr=E_INVALIDARG;
                }
            }
            if(FAILED(hr)){
                ++growth_failures_;
                if(!primary_||hr==DXGI_ERROR_DEVICE_REMOVED||hr==DXGI_ERROR_DEVICE_RESET||hr==DXGI_ERROR_DEVICE_HUNG)
                    return hr;
            }else{
                primary_=std::move(next);capacity_=wanted;base_=0;++creates_;
            }
        }
        // Publish the new epoch and release completed overflow only after
        // growth succeeds or the existing primary is chosen as the fallback.
        active = primary_;
        spills.clear();
        cursor = {0, capacity_, base_};
        demand_ = 0;
        ++epochs_;
        return S_OK;
    }
    // Called only after an actual descriptor allocation succeeds. Saturation
    // limits primary growth,NOT the original overflow/request capacity.
    void Observe(uint32_t count)noexcept {
        const uint64_t total=uint64_t(demand_)+count;
        demand_=uint32_t(total>maximum_?maximum_:total);
    }
    const Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& Primary()const noexcept{return primary_;}
    uint32_t Capacity()const noexcept{return capacity_;}
    uint32_t Demand()const noexcept{return demand_;}
    uint64_t HeapCreates()const noexcept{return creates_;}
    uint64_t GrowthFailures()const noexcept{return growth_failures_;}
    uint64_t Epochs()const noexcept{return epochs_;}
};
} // namespace temp_recomp
