// Shared native D3D12 small-texture storage. No Xbox structures or title state.
#pragma once
#include "d3d12_texture_2d_footprints.h"
#include "d3d12_texture_allocation_sizes.h"
#include "d3d12_texture_residency.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <memory>
#include <mutex>
#include <new>
#include <utility>
#include <vector>

namespace temp_recomp {
// The caller must retain the returned resource until its real GPU use completes,
// exactly as for a committed resource. Its private IUnknown lease owns the heap
// range through EVERY existing COM owner; the pool itself need not outlive it.
// Each resource is activated on the supplied command list before its first use.
class D3D12SmallTexturePool {
    using Heap = Microsoft::WRL::ComPtr<ID3D12Heap>;
    using Resource = Microsoft::WRL::ComPtr<ID3D12Resource>;
    static constexpr uint32_t PageBytes = D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT;
    static constexpr uint32_t BlockBytes = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    static constexpr uint32_t DenseBlockBytes = 3 * BlockBytes;
    // Each of these sizes takes its own regular heap unless smaller
    // textures can fill the tail. Four fit together in a dense heap.
    static constexpr bool FitsDenseCohort(uint32_t pages) noexcept {
        return pages > BlockBytes / (2 * PageBytes) && pages <= DenseBlockBytes / (4 * PageBytes);
    }
    static constexpr uint64_t RegularCohortLease = uint64_t{1} << 63;
    struct Block {
        Heap heap;
        std::atomic<uint64_t> used{0};
        uint32_t bytes = BlockBytes;
    };
    struct Range {
        std::shared_ptr<Block> block;
        uint64_t mask=0;
        uint32_t offset=0;
        Range() = default;
        Range(std::shared_ptr<Block> b,uint64_t m,uint32_t o) noexcept
            :block(std::move(b)),mask(m),offset(o){}
        Range(const Range&)=delete;
        Range& operator=(const Range&)=delete;
        Range(Range&& other) noexcept
            :block(std::move(other.block)),mask(other.mask),offset(other.offset){}
        Range& operator=(Range&& other) noexcept {
            if(this!=&other){Release();block=std::move(other.block);mask=other.mask;offset=other.offset;}
            return *this;
        }
        ~Range(){Release();}
        void Release() noexcept {
            if(block){block->used.fetch_and(~mask,std::memory_order_release);block.reset();}
        }
        explicit operator bool()const noexcept{return bool(block);}
    };
    class Lease final:public IUnknown {
        std::atomic<ULONG> refs_{1};
        Range range_;
    public:
        explicit Lease(Range&& range) noexcept:range_(std::move(range)){}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out)override {
            if(!out)return E_POINTER;
            *out=nullptr;
            if(iid!=__uuidof(IUnknown))return E_NOINTERFACE;
            *out=static_cast<IUnknown*>(this);AddRef();return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef()override{return refs_.fetch_add(1,std::memory_order_relaxed)+1;}
        ULONG STDMETHODCALLTYPE Release()override {
            const auto left=refs_.fetch_sub(1,std::memory_order_acq_rel)-1;
            if(!left)delete this;
            return left;
        }
    };
    // Unique helper-owned key. No caller may replace this resource lifetime data.
    static constexpr GUID LeaseKey{0x6eaece9a,0xef4c,0x4415,{0xa5,0x80,0x09,0xc0,0x58,0x7a,0x44,0xbc}};
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    D3D12TextureResidency* residency_ = nullptr;
    std::vector<std::weak_ptr<Block>> blocks_;
    mutable std::mutex mutex_;
    uint64_t created_=0,placed_=0,failures_=0,activations_=0;

    static Range Reserve(const std::shared_ptr<Block>& block, uint32_t pages, bool cohort) noexcept {
        const uint64_t page_mask = (uint64_t(1) << (block->bytes / PageBytes)) - 1;
        const uint64_t run = (uint64_t(1) << pages) - 1;
        auto used = block->used.load(std::memory_order_acquire);
        while (true) {
            uint64_t starts = ~used & page_mask;
            // A start remains valid when two overlapping free runs cover the
            // longer range. Double the tested length until it covers pages.
            for (uint32_t length = 1; starts && length < pages;) {
                const uint32_t step = std::min(length, pages - length);
                starts &= starts >> step;
                length += step;
            }
            if (!starts) return {};
            const uint32_t first = std::countr_zero(starts);
            uint64_t mask = run << first;
            if (block->bytes == BlockBytes && cohort) mask |= RegularCohortLease;
            if (block->used.compare_exchange_weak(used, used | mask, std::memory_order_acq_rel,
                                                  std::memory_order_acquire))
                return Range(block, mask, first * PageBytes);
        }
    }
public:
    struct Snapshot {
        uint64_t live_heaps=0,heap_bytes=0,occupied_bytes=0;
        uint64_t heaps_created=0,resources_placed=0,failures=0,alias_activations=0;
    };
    D3D12SmallTexturePool()=default;
    // A bound pool records on the residency batch's submission thread. The
    // batch must outlive recording and succeed before executing its copies.
    explicit D3D12SmallTexturePool(D3D12TextureResidency& residency) noexcept : residency_(&residency) {}
    D3D12SmallTexturePool(const D3D12SmallTexturePool&)=delete;
    D3D12SmallTexturePool&operator=(const D3D12SmallTexturePool&)=delete;

    // S_FALSE means the original committed path is preferable/required. Failed
    // attempts publish no resource and release their range. The caller can then
    // use its original committed allocation and original error handling.
    HRESULT TryCreate(ID3D12Device* device,ID3D12GraphicsCommandList* commands,
                      const D3D12_RESOURCE_DESC& original,D3D12_RESOURCE_STATES state,
                      Resource& output, D3D12TextureAllocationSizes* sizes = nullptr)noexcept {
        if(output)return E_INVALIDARG;
        if(!device||!commands)return E_POINTER;
        const bool sampled_texture = original.Flags == D3D12_RESOURCE_FLAG_NONE ||
                                     original.Flags == D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if(original.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D||original.Alignment||
           original.SampleDesc.Count!=1||original.SampleDesc.Quality||
           !sampled_texture||original.Layout!=D3D12_TEXTURE_LAYOUT_UNKNOWN||
           !original.Width||!original.Height||!original.DepthOrArraySize||!original.MipLevels)
            return S_FALSE;
        // Small placement checks the most-detailed mip against a 64 KiB limit.
        // Tight block storage is a lower bound. Let the driver size every
        // shape that can still qualify.
        const auto shape = Texture2DFootprints::Describe(original);
        if (shape && uint64_t(shape.width / shape.block) * (shape.height / shape.block) *
                         shape.bytes_per_block > BlockBytes)
            return S_FALSE;

        auto compact_desc=original;compact_desc.Alignment=PageBytes;
        const auto allocation = sizes ? sizes->Query(*device, compact_desc)
            : device->GetResourceAllocationInfo(0, 1, &compact_desc);
        // The admitted original descriptor uses the default 64 KiB alignment.
        // A valid driver-sized range below 64 KiB already proves a saving.
        if(allocation.Alignment!=PageBytes||!allocation.SizeInBytes||
           allocation.SizeInBytes>=BlockBytes||allocation.SizeInBytes%PageBytes)return S_FALSE;
        try {
            std::lock_guard<std::mutex> lock(mutex_);
            if(device_&&device_.Get()!=device)return E_INVALIDARG;
            if(!device_)device_=device;
            const auto pages=uint32_t(allocation.SizeInBytes/PageBytes);
            const bool cohort = FitsDenseCohort(pages);
            uint32_t regular_cohort = 0;
            Range range;
            bool deferred_heap = false;
            for(auto it=blocks_.begin();it!=blocks_.end();){
                if(auto block=it->lock()){
                    if (cohort && (block->used.load(std::memory_order_relaxed) & RegularCohortLease))
                        ++regular_cohort;
                    if (cohort || block->bytes == BlockBytes) range=Reserve(block,pages,cohort);
                    if(range)break;
                    ++it;
                }else it=blocks_.erase(it);
            }
            if(!range){
                auto block=std::make_shared<Block>();
                // Use the larger heap only after concurrent textures
                // already need four separate regular heaps.
                if (cohort && regular_cohort >= 4) block->bytes = DenseBlockBytes;
                D3D12_HEAP_DESC desc{};desc.SizeInBytes=block->bytes;
                desc.Alignment=BlockBytes;desc.Properties.Type=D3D12_HEAP_TYPE_DEFAULT;
                desc.Flags=D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;
                const auto hr = residency_ && state == D3D12_RESOURCE_STATE_COPY_DEST
                    ? residency_->CreateSmallHeap(*device, desc, block->heap, deferred_heap)
                    : device->CreateHeap(&desc, IID_PPV_ARGS(&block->heap));
                if(hr!=S_OK||!block->heap){++failures_;return FAILED(hr)?hr:E_UNEXPECTED;}
                blocks_.emplace_back(block);++created_;range=Reserve(block,pages,cohort);
            }
            if(!range){++failures_;return E_OUTOFMEMORY;}
            // Also keep the heap alive through local resource destruction on
            // an attachment failure,after the unbound lease releases its range.
            const auto block_guard=range.block;
            Resource resource;
            auto hr=device->CreatePlacedResource(range.block->heap.Get(),range.offset,&compact_desc,state,nullptr,IID_PPV_ARGS(&resource));
            if(FAILED(hr)){++failures_;return hr;}
            auto* lease=new(std::nothrow)Lease(std::move(range));
            if(!lease){++failures_;return E_OUTOFMEMORY;}
            hr=resource->SetPrivateDataInterface(LeaseKey,lease);
            lease->Release();
            if(FAILED(hr)){++failures_;return hr;}
            if(deferred_heap)residency_->KeepHeapForNextSubmit(*block_guard->heap.Get());
            D3D12_RESOURCE_BARRIER barrier{};barrier.Type=D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
            barrier.Aliasing.pResourceAfter=resource.Get();commands->ResourceBarrier(1,&barrier);
            ++activations_;++placed_;output=std::move(resource);return S_OK;
        }catch(const std::bad_alloc&){return E_OUTOFMEMORY;}
        catch(...){return E_FAIL;}
    }
    Snapshot Inspect()const {
        std::lock_guard<std::mutex> lock(mutex_);
        Snapshot result;result.heaps_created=created_;result.resources_placed=placed_;
        result.failures=failures_;result.alias_activations=activations_;
        for(const auto&weak:blocks_)if(auto block=weak.lock()){
            ++result.live_heaps;result.heap_bytes+=block->bytes;
            const auto used=block->used.load(std::memory_order_acquire);
            result.occupied_bytes+=uint64_t(std::popcount(used & ~RegularCohortLease))*PageBytes;
        }
        return result;
    }
};
} // namespace temp_recomp
