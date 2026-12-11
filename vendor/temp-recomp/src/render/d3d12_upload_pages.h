#pragma once
// Additional native scratch storage only. No Xbox types,commands,waits or
// implicit GPU completion. The primary arena remains owned by its caller.
#include "d3d12_upload.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include <vector>

namespace temp_recomp {
// Exact original borrowed-primary contract. S_FALSE means no room;it never
// allocates,marks a spill or changes the cursor. Invalid inputs stay failures.
inline HRESULT TryD3D12PrimaryUpload(ID3D12Device*device,ID3D12Resource*arena,
    uint8_t*mapped,uint64_t capacity,uint64_t&used,uint64_t bytes,uint64_t alignment,
    D3D12UploadSlice&output,const D3D12_GPU_VIRTUAL_ADDRESS*arena_gpu=nullptr){
    output={};constexpr uint64_t granularity=D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT,max=std::numeric_limits<uint64_t>::max();
    if(!device||!arena||!mapped||used>capacity||!alignment||(alignment&(alignment-1))||alignment>granularity||used>max-(alignment-1))return E_INVALIDARG;
    const auto offset=(used+alignment-1)&~(alignment-1);
    if(offset>capacity||bytes>capacity-offset)return S_FALSE;
    const auto address=arena_gpu?*arena_gpu:arena->GetGPUVirtualAddress();if(address>max-offset)return E_INVALIDARG;
    output={arena,offset,mapped+offset,address+offset};used=offset+bytes;return S_OK;
}
class D3D12UploadPages {
    struct Page {
        Microsoft::WRL::ComPtr<ID3D12Resource>resource;
        uint8_t* mapped=nullptr;
        uint64_t bytes=0,used=0;
        // A nonzero base is a transient subrange of a peer primary.
        uint64_t base=0;
        D3D12_GPU_VIRTUAL_ADDRESS gpu=0;
        uint64_t last_use_present=0;
    };
    std::vector<Page>pages_;
    uint64_t bytes_=0,used_=0,created_=0;
    bool borrowed_page_ = false;
    struct NoReuse {
        bool operator()(uint64_t,uint64_t,D3D12UploadSlice&)const noexcept{return false;}
    };
public:
    static constexpr uint64_t PreferredPageBytes = 2ull << 20;

    // A small primary can adopt a larger spill page after its fence completes.
    // Keep the same spill size after promotion so completed pages can be lent.
    static constexpr uint64_t PreferredSpillPageBytes(uint64_t primary) noexcept {
        constexpr uint64_t promotable = PreferredPageBytes + PreferredPageBytes / 2;
        return primary >= PreferredPageBytes && primary <= promotable ? promotable : PreferredPageBytes;
    }
    static constexpr uint64_t FirstSupplementBytes(uint64_t primary, uint64_t required,
                                                   uint64_t preferred) noexcept {
        constexpr uint64_t mature_primary = 3ull << 20;
        constexpr uint64_t small_request_limit = 128ull << 10;
        constexpr uint64_t small_supplement = 1ull << 20;
        if (primary == mature_primary && required <= small_request_limit && preferred > small_supplement)
            return small_supplement;
        return preferred;
    }

    D3D12UploadPages()=default;
    D3D12UploadPages(const D3D12UploadPages&)=delete;
    D3D12UploadPages&operator=(const D3D12UploadPages&)=delete;
    D3D12UploadPages(D3D12UploadPages&&other)noexcept{*this=std::move(other);}
    D3D12UploadPages&operator=(D3D12UploadPages&&other)noexcept{
        if(this!=&other){pages_=std::move(other.pages_);other.pages_.clear();bytes_=std::exchange(other.bytes_,0);used_=std::exchange(other.used_,0);created_=std::exchange(other.created_,0);borrowed_page_=std::exchange(other.borrowed_page_,false);}
        return*this;
    }
    uint64_t Bytes()const noexcept{return bytes_;}
    uint64_t Used()const noexcept{return used_;}
    uint64_t Created()const noexcept{return created_;}
    size_t Count()const noexcept{return pages_.size();}
    bool HasBorrowedPage() const noexcept { return borrowed_page_; }

    template<class Observe>
    void ObservePages(const Observe& observe) const {
        for (const auto& page : pages_)
            observe(page.bytes, page.used, page.last_use_present, page.base != 0);
    }

    // S_FALSE requests the caller's actual original spill/failure handling.
    // A failed attempt publishes no slice and preserves every existing page.
    // Callers that retire idle pages supply the current present on each use.
    template<class Ops=D3D12UploadOps,class Reuse=NoReuse,class ExactReuse=NoReuse>
    HRESULT Allocate(ID3D12Device*device,uint64_t primary_bytes,uint64_t maximum,
        uint64_t bytes,uint64_t alignment,D3D12UploadSlice&output,const Ops&ops={},
        const Reuse&reuse={},uint64_t present=0,bool small_first_supplement=false,
        bool small_second_supplement=false,const ExactReuse& reuse_exact={}, bool compact_shared_pages=false){
        output={};
        constexpr uint64_t granularity=D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        constexpr uint64_t max=std::numeric_limits<uint64_t>::max();
        if(!device||!primary_bytes||primary_bytes>maximum||primary_bytes%granularity||maximum%granularity||
           !bytes||!alignment||(alignment&(alignment-1))||alignment>granularity)return E_INVALIDARG;
        if(bytes_>maximum-primary_bytes)return S_FALSE;
        for(auto&page:pages_){
            if(page.used>max-(alignment-1))return E_INVALIDARG;
            const auto at=(page.used+alignment-1)&~(alignment-1);
            if(at<=page.bytes&&bytes<=page.bytes-at){
                if(page.gpu>max-at)return E_INVALIDARG;
                const auto consumed=at+bytes-page.used;
                output={page.resource.Get(),page.base+at,page.mapped+at,page.gpu+at};
                page.last_use_present=present;
                page.used=at+bytes;used_+=consumed;return S_OK;
            }
        }
        if(bytes_>maximum-primary_bytes||bytes>max-(granularity-1))return S_FALSE;
        const auto remaining=maximum-primary_bytes-bytes_;
        const auto required=(bytes+granularity-1)&~(granularity-1);
        if(required>remaining)return S_FALSE;
        const auto preferred = PreferredSpillPageBytes(primary_bytes);
        auto capacity = std::min(remaining, std::max(required, preferred));
        // Preserve the first ordinary spill. A tiny second spill after two
        // full-sized arenas can use bounded geometry/constant scratch.
        constexpr uint64_t small_tail_capacity = 1048576;
        constexpr uint64_t small_tail_request = 4096;
        const bool small_tail = capacity > small_tail_capacity && primary_bytes == preferred &&
            pages_.size() == 1 && pages_.front().bytes == preferred && bytes <= small_tail_request;
        // A fixed bound also limits metadata and worst-case search cost.
        if(pages_.size()>=32)return S_FALSE;
        if (small_tail && reuse(bytes, small_tail_capacity, output)) return S_OK;
        if (reuse(bytes, capacity, output)) return S_OK;
        const auto reuse_capacity = capacity;
        if (small_tail) capacity = small_tail_capacity;
        // Keep the ordinary completed-donor and tail selection first. Only a
        // genuinely new first spill on the promoted primary can shrink.
        if (small_first_supplement && pages_.empty())
            capacity = FirstSupplementBytes(primary_bytes, required, capacity);
        // A small second request can start with one MiB after a standard
        // two-MiB arena and its first spill. Try completed owners first.
        if (small_second_supplement && primary_bytes == PreferredPageBytes &&
            pages_.size() == 1 && pages_.front().bytes == preferred && required == granularity)
            capacity = std::min(capacity, small_tail_capacity);
        // A shared arena can reuse completed uploads at this smaller width.
        // Preserve the full request and try completed owners before creating backing.
        if (compact_shared_pages && capacity > PreferredPageBytes)
            capacity = std::max(required, PreferredPageBytes);
        // Completed owners at the final smaller width can satisfy a request
        // the normal preferred-width search could not. The small tail already searched its width.
        if (!small_tail && capacity < reuse_capacity && reuse_exact(bytes, capacity, output)) return S_OK;
        Page page;page.bytes=capacity;
        const auto result=CreateD3D12UploadBuffer(device,capacity,page.resource,page.mapped,ops);
        if(FAILED(result))return result;
        page.gpu=page.resource->GetGPUVirtualAddress();
        if(page.gpu>max-bytes)return E_INVALIDARG;
        page.last_use_present=present;
        page.used=bytes;
        // Vector failure releases the new local resource without publication.
        pages_.push_back(std::move(page));bytes_+=capacity;used_+=bytes;++created_;
        auto&stored=pages_.back();output={stored.resource.Get(),0,stored.mapped,stored.gpu};return S_OK;
    }
    // The caller reserves a fenced peer range and supplies the checked
    // budget of the page currently being allocated.
    bool UseBorrowedPage(const D3D12UploadSlice& range, uint64_t capacity, uint64_t bytes,
                         uint64_t present, D3D12UploadSlice& output) {
        if (borrowed_page_ || !range.res || !range.cpu || !range.off || !bytes ||
            bytes > capacity || range.off % D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT ||
            range.off > UINT64_MAX - capacity ||
            range.gpu > UINT64_MAX - capacity || bytes_ > UINT64_MAX - capacity)
            return false;
        Page page;
        page.resource = range.res;
        page.mapped = range.cpu;
        page.gpu = range.gpu;
        page.base = range.off;
        page.bytes = capacity;
        page.used = bytes;
        page.last_use_present = present;
        pages_.push_back(std::move(page));
        borrowed_page_ = true;
        bytes_ += capacity;
        used_ += bytes;
        output = range;
        return true;
    }

    // Publish both ranges only after the dedicated allocation succeeds.
    // The borrowed suffix has the same reset lifetime as other scratch pages.
    template<class Ops = D3D12UploadOps>
    HRESULT AllocateSplitFirstPage(ID3D12Device* device, uint64_t dedicated,
            const D3D12UploadSlice& loan, uint64_t loan_bytes, uint64_t bytes,
            uint64_t present, D3D12UploadSlice& output, const Ops& ops = {}) {
        output = {};
        constexpr uint64_t alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        if (!pages_.empty() || !device || !bytes || bytes > dedicated ||
            dedicated % alignment || !loan.res || !loan.cpu || !loan.off ||
            loan.off % alignment || !loan_bytes || loan_bytes % alignment ||
            loan.off > UINT64_MAX - loan_bytes || loan.gpu > UINT64_MAX - loan_bytes ||
            dedicated > UINT64_MAX - loan_bytes)
            return S_FALSE;
        try {
            pages_.reserve(2);
        } catch (const std::bad_alloc&) {
            return E_OUTOFMEMORY;
        }
        Page first;
        const auto status = CreateD3D12UploadBuffer(device, dedicated, first.resource, first.mapped, ops);
        if (status != S_OK) return status;
        first.bytes = dedicated;
        first.used = bytes;
        first.gpu = first.resource->GetGPUVirtualAddress();
        first.last_use_present = present;
        if (first.gpu > UINT64_MAX - dedicated) return E_INVALIDARG;
        Page peer;
        peer.resource = loan.res;
        peer.mapped = loan.cpu;
        peer.bytes = loan_bytes;
        peer.base = loan.off;
        peer.gpu = loan.gpu;
        peer.last_use_present = present;
        pages_.push_back(std::move(first));
        pages_.push_back(std::move(peer));
        bytes_ = dedicated + loan_bytes;
        used_ = bytes;
        ++created_;
        borrowed_page_ = true;
        const auto& stored = pages_.front();
        output = {stored.resource.Get(), 0, stored.mapped, stored.gpu};
        return S_OK;
    }

    // Only a submitted, completed owner can lend a page. Its entire capacity
    // must fit the receiver's remaining budget. Keep a larger page reserved
    // when the donor used it on its latest submission.
    uint64_t CompletedPageCapacity(uint64_t completed, uint64_t submitted,
        uint64_t minimum, uint64_t maximum) const noexcept {
        if (completed == UINT64_MAX || !submitted || submitted > completed || !minimum || minimum > maximum)
            return 0;
        uint64_t best = 0;
        for (const auto& page : pages_) {
            if (page.base) continue;
            if (page.bytes == minimum) return minimum;
            if (!page.used && page.bytes > minimum && page.bytes <= maximum && (!best || page.bytes < best))
                best = page.bytes;
        }
        return best;
    }

    // Allocate calls this on a miss after checking the destination page budget.
    // A different, submitted frame can donate a page only after all of its GPU
    // commands have retired. Preserve the native resource and its mapping.
    bool TakeCompletedPage(D3D12UploadPages&donor,uint64_t completed,uint64_t submitted,
        uint64_t bytes,uint64_t capacity,D3D12UploadSlice&output,bool unused_only=false,uint64_t present=0){
        if(&donor==this||completed==UINT64_MAX||!submitted||submitted>completed||!bytes||bytes>capacity)
            return false;
        const auto source=std::find_if(donor.pages_.begin(),donor.pages_.end(),
            [capacity,unused_only](const auto&page){return !page.base && page.bytes==capacity && (!unused_only || !page.used);});
        if(source==donor.pages_.end())return false;

        // The destination may need vector storage. Take a reference first so
        // an allocation failure leaves the donor and accounting intact.
        pages_.push_back(*source);
        auto&page=pages_.back();
        donor.bytes_-=capacity;
        donor.used_-=source->used;
        donor.pages_.erase(source);
        bytes_+=capacity;
        used_+=bytes;
        page.last_use_present=present;
        page.used=bytes;
        output={page.resource.Get(),0,page.mapped,page.gpu};
        return true;
    }
    // Reuse a larger allocation already paid for by this frame. Promotion
    // keeps the resource and its mapping intact; only the old primary retires.
    bool PromoteCompletedPage(ID3D12Fence* fence, uint64_t submitted, bool fresh_list,
        Microsoft::WRL::ComPtr<ID3D12Resource>& primary, uint8_t*& mapped,
        D3D12_GPU_VIRTUAL_ADDRESS& gpu, uint64_t& capacity) noexcept {
        if (!fresh_list || !fence || used_ || !primary || !mapped || !capacity || bytes_ <= capacity)
            return false;
        auto selected = pages_.end();
        for (auto page = pages_.begin(); page != pages_.end(); ++page)
            if (!page->base && page->bytes > capacity && (selected == pages_.end() || page->bytes > selected->bytes))
                selected = page;
        if (selected == pages_.end()) return false;
        const auto completed = fence->GetCompletedValue();
        if (completed == UINT64_MAX || completed < submitted) return false;
        primary = std::move(selected->resource);
        mapped = selected->mapped;
        gpu = selected->gpu;
        capacity = selected->bytes;
        bytes_ -= selected->bytes;
        pages_.erase(selected);
        return true;
    }
    // Caller has discarded ALL slices and reset its command list. A current
    // actual completion value is mandatory;no extra wait or query occurs here.
    bool Reset(uint64_t completed,uint64_t submitted,bool fresh_list)noexcept{
        if(!fresh_list||completed==std::numeric_limits<uint64_t>::max()||completed<submitted)return false;
        if (borrowed_page_) {
            const auto page = std::find_if(pages_.begin(), pages_.end(),
                                          [](const Page& page) { return page.base != 0; });
            bytes_ -= page->bytes;
            pages_.erase(page);
            borrowed_page_ = false;
        }
        for(auto&page:pages_)page.used=0;used_=0;return true;
    }
    // The age follows the page across arena transfers. Release only from the
    // freshly reset slot after its submitted GPU work has completed.
    uint64_t ReleaseIdle(uint64_t completed,uint64_t submitted,bool fresh_list,
                         uint64_t present,uint64_t idle_presents) noexcept {
        if(!fresh_list||!submitted||completed==UINT64_MAX||completed<submitted||used_||!idle_presents)return 0;
        uint64_t released=0;
        std::erase_if(pages_,[&](const Page& page){
            if(present<page.last_use_present||present-page.last_use_present<idle_presents)return false;
            released+=page.bytes;
            return true;
        });
        bytes_-=released;
        return released;
    }
    bool Release(uint64_t completed,uint64_t submitted,bool fresh_list)noexcept{
        if(!Reset(completed,submitted,fresh_list))return false;
        pages_.clear();bytes_=0;return true;
    }
};
}
