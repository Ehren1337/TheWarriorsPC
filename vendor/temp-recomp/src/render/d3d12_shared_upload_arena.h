#pragma once

#include "d3d12_texture_upload_tail.h"
#include "d3d12_producer_upload_pages.h"
#include <algorithm>
#include <array>
#include <bit>
#include <climits>

namespace temp_recomp {

// One mapped resource and two allocation fronts. A slot owns its front until
// a real submission retires it or the caller resets its completed command list.
class D3D12SharedUploadArena {
    static constexpr unsigned NoSlot = UINT_MAX;
    struct Lane {
        unsigned slot = NoSlot;
        uint64_t edge = 0;
        uint64_t fence = 0;
        bool pending = false;
    };
    std::array<Lane, 2> lanes_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> resource_;
    D3D12TextureUploadTail tail_;
    uint8_t* mapped_ = nullptr;
    uint64_t capacity_ = 0, gpu_ = 0, completed_ = 0, submitted_ = 0;
    uint64_t loan_fence_ = 0;
    uint64_t producer_limit_ = 0;
    D3D12ProducerUploadPages producer_pages_;

    uint64_t MainLimit() const noexcept { return producer_limit_ ? producer_limit_ : capacity_; }
    unsigned slot_ = NoSlot, loan_slot_ = NoSlot;

public:
    D3D12SharedUploadArena() = default;
    D3D12SharedUploadArena(const D3D12SharedUploadArena&) = delete;
    D3D12SharedUploadArena& operator=(const D3D12SharedUploadArena&) = delete;

    HRESULT Initialize(ID3D12Device* device, uint64_t capacity) {
        if (resource_ || !capacity || capacity % D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)
            return E_INVALIDARG;
        const auto result = CreateD3D12UploadBuffer(device, capacity, resource_, mapped_);
        if (FAILED(result)) return result;
        capacity_ = capacity;
        gpu_ = resource_->GetGPUVirtualAddress();
        return result;
    }

    // Adoption takes an already mapped upload buffer after every previous
    // use and texture loan has completed. A refusal leaves the caller's
    // resource unchanged and never creates a new allocation or mapping.
    bool AdoptMappedBuffer(Microsoft::WRL::ComPtr<ID3D12Resource>& buffer, uint8_t* mapped,
                            uint64_t capacity, D3D12_GPU_VIRTUAL_ADDRESS gpu) noexcept {
        if (resource_ || !buffer || !mapped || !capacity || !gpu ||
            capacity % D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT || gpu > UINT64_MAX - capacity)
            return false;
        const auto description = buffer->GetDesc();
        if (description.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || description.Width != capacity ||
            buffer->GetGPUVirtualAddress() != gpu)
            return false;
        resource_ = std::move(buffer);
        mapped_ = mapped;
        capacity_ = capacity;
        gpu_ = gpu;
        return true;
    }

    // Attach the producer to a disjoint suffix of the existing owner.
    // Only the render thread changes ordinary upload lane ownership.
    bool ReserveProducerTail(uint32_t bytes, uint32_t page_bytes, ID3D12Fence* completion = nullptr) noexcept {
        if (!resource_ || producer_limit_ || !bytes || bytes % 256 || bytes > capacity_ / 4 ||
            loan_slot_ != NoSlot || lanes_[1].slot != NoSlot)
            return false;
        const uint64_t start = capacity_ - bytes;
        if (lanes_[0].edge > start || gpu_ > UINT64_MAX - start) return false;
        const D3D12UploadSlice storage{resource_.Get(), start, mapped_ + start, gpu_ + start};
        if (!producer_pages_.Attach(storage, bytes, page_bytes, completion)) return false;
        producer_limit_ = start;
        return true;
    }

    // Stop handing out write pages only after all their actual owners and
    // fence uses have cleared. Active pages always keep the suffix excluded.
    bool ReturnProducerTail() noexcept {
        if (!producer_limit_ || !producer_pages_.Detach()) return false;
        producer_limit_ = 0;
        return true;
    }

    D3D12ProducerUploadPages& ProducerPages() noexcept { return producer_pages_; }

    bool Observe(uint64_t completed) noexcept {
        if (completed == UINT64_MAX) return false;
        completed_ = std::max(completed_, completed);
        for (auto& lane : lanes_) {
            if (lane.slot != slot_ && !lane.pending && lane.fence <= completed_)
                lane = {};
        }
        if (loan_fence_ && loan_fence_ <= completed_) {
            tail_.Collect(completed_);
            loan_fence_ = 0;
            loan_slot_ = NoSlot;
        }
        return true;
    }

    // A successful host list reset/discard must precede this call. Allocation
    // pending on an unsubmitted list is deliberately refused.
    bool ResetSlot(unsigned slot, uint64_t required, uint64_t completed) noexcept {
        if (!resource_ || slot == NoSlot || completed == UINT64_MAX || required > completed ||
            (loan_slot_ == slot && (!loan_fence_ || loan_fence_ > completed)))
            return false;
        for (const auto& lane : lanes_) {
            if (lane.slot == slot && (lane.pending || lane.fence > completed))
                return false;
        }
        slot_ = slot;
        for (auto& lane : lanes_) {
            if (lane.slot == slot) lane = {};
        }
        return Observe(completed);
    }

    bool Submitted(unsigned slot, uint64_t fence) noexcept {
        if (slot == NoSlot || slot != slot_ || fence <= submitted_ || fence == UINT64_MAX)
            return false;
        submitted_ = fence;
        for (auto& lane : lanes_) {
            if (lane.slot == slot) {
                lane.fence = fence;
                lane.pending = false;
            }
        }
        if (loan_slot_ == slot && !loan_fence_) {
            tail_.Submitted(slot, fence);
            loan_fence_ = fence;
        }
        return true;
    }

    bool TryAllocate(uint64_t bytes, uint64_t alignment, D3D12UploadSlice& output) noexcept {
        output = {};
        if (slot_ == NoSlot || !std::has_single_bit(alignment) ||
            alignment > D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)
            return false;
        auto& left = lanes_[0];
        auto& right = lanes_[1];
        const bool from_right = right.slot == slot_ || (left.slot != slot_ && left.slot != NoSlot);
        auto& own = from_right ? right : left;
        if (own.slot != NoSlot && own.slot != slot_) return false;
        const auto low = left.slot == NoSlot ? 0 : left.edge;
        const auto high = right.slot == NoSlot ? tail_.Limit(resource_.Get(), MainLimit()) : right.edge;
        if (low > high || bytes > high - low) return false;
        const auto mask = alignment - 1;
        if (!from_right && low > UINT64_MAX - mask) return false;
        const auto offset = from_right ? (high - bytes) & ~mask : (low + mask) & ~mask;
        if (offset < low || offset > high || bytes > high - offset || gpu_ > UINT64_MAX - offset)
            return false;
        own.slot = slot_;
        own.edge = from_right ? offset : offset + bytes;
        own.pending = true;
        output = {resource_.Get(), offset, mapped_ + offset, gpu_ + offset};
        return true;
    }

    // Reserve part of the current lane for a scratch page. The callback may
    // publish a page into the slot's allocator but does not mutate the arena.
    // Failed admission leaves the same space available to ordinary uploads.
    template<class Publish>
    bool TryScratchPage(uint64_t bytes, const Publish& publish) {
        constexpr uint64_t alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        if (!bytes || bytes % alignment) return false;
        struct Undo {
            std::array<Lane, 2>& lanes;
            const std::array<Lane, 2> previous;
            bool published = false;
            ~Undo() { if (!published) lanes = previous; }
        } undo{lanes_, lanes_};
        D3D12UploadSlice range;
        if (!TryAllocate(bytes, alignment, range) || !range.off || !publish(range)) return false;
        undo.published = true;
        return true;
    }

    // Retry only a failed primary request using a newly observed queue fence.
    // The active recording and every still-pending front retain ownership.
    HRESULT RetryAfterCompletion(uint64_t completed, uint64_t bytes, uint64_t alignment,
                                 D3D12UploadSlice& output) noexcept {
        output = {};
        if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
        if (completed <= completed_) return S_FALSE;
        Observe(completed);
        return TryAllocate(bytes, alignment, output) ? S_OK : S_FALSE;
    }

    // Give a texture the existing copy-only suffix when that end is vacant.
    // Held ordinary allocations remain in the prefix; new lanes honor Limit.
    bool BorrowTextureTail(uint64_t bytes, uint64_t minimum, D3D12UploadSlice& output) noexcept {
        output = {};
        if (slot_ == NoSlot || lanes_[1].slot != NoSlot ||
            !tail_.Borrow(resource_.Get(), mapped_, gpu_, MainLimit(),
                          lanes_[0].slot == NoSlot ? 0 : lanes_[0].edge,
                          0, completed_, slot_, bytes, output, minimum))
            return false;
        loan_slot_ = slot_;
        return true;
    }

    void CancelTextureTail(const D3D12UploadSlice& slice) noexcept {
        tail_.Cancel(slice);
        if (tail_.Limit(resource_.Get(), MainLimit()) == MainLimit())
            loan_slot_ = NoSlot;
    }

    HRESULT AllocateOverflow(ID3D12Device* device, uint64_t bytes, uint64_t alignment,
        std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>>& retired,
        D3D12UploadSlice& output, bool& spill) {
        uint64_t used = 0;
        return AllocateD3D12Upload(device, resource_.Get(), mapped_, 0, used, bytes, alignment,
                                  retired, output, spill, D3D12UploadOps{}, &gpu_);
    }

    // Call after the active command list has discarded its CPU upload
    // references. Inactive fronts and submitted copy tails still protect
    // the physical resource until their actual queue fences complete.
    bool ReleaseCompleted(uint64_t completed) noexcept {
        if (!resource_) return true;
        if (!Observe(completed) || producer_limit_ || loan_slot_ != NoSlot ||
            std::any_of(lanes_.begin(), lanes_.end(), [](const auto& lane) { return lane.slot != NoSlot; }))
            return false;
        resource_.Reset();
        mapped_ = nullptr;
        capacity_ = gpu_ = completed_ = submitted_ = 0;
        slot_ = NoSlot;
        return true;
    }

    ID3D12Resource* Resource() const noexcept { return resource_.Get(); }
};

} // namespace temp_recomp
