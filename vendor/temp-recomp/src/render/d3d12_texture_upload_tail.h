#pragma once

#include "d3d12_upload.h"
#include <cstdint>

namespace temp_recomp {

// Reserve a copy-only suffix for one submission in another primary upload
// buffer. Protect the lender's prefix and keep the resource through its fence.
class D3D12TextureUploadTail {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource_;
    uint64_t offset_ = 0;
    uint64_t previous_offset_ = 0;
    uint64_t fence_ = 0;
    unsigned borrower_ = 0;
    // The borrower's page retains this resource until its allocator resets.
    ID3D12Resource* scratch_lender_ = nullptr;
    uint64_t scratch_offset_ = 0;
    uint64_t independent_scratch_end_ = 0;
    unsigned scratch_borrower_ = 0;

public:
    // A lease always starts on D3D12's standard texture boundary. Compact
    // texture footprints can use the same lease with a smaller alignment.
    static constexpr bool SupportsAlignment(uint64_t alignment) noexcept {
        return alignment && !(alignment & (alignment - 1)) && alignment <= D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    }

    uint64_t Limit(ID3D12Resource* resource, uint64_t capacity) const noexcept {
        if (resource && resource == scratch_lender_) return scratch_offset_;
        return resource && resource == resource_.Get() ? offset_ : capacity;
    }

    bool Borrow(ID3D12Resource* resource, uint8_t* mapped, uint64_t gpu,
                uint64_t capacity, uint64_t used, uint64_t peer_fence,
                uint64_t completed, unsigned borrower, uint64_t bytes,
                D3D12UploadSlice& output,
                uint64_t minimum = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) noexcept {
        constexpr uint64_t alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        if (!resource || !mapped || completed == UINT64_MAX || !bytes ||
            (resource == scratch_lender_ &&
             (!independent_scratch_end_ || borrower != scratch_borrower_)) ||
            (resource_ && (resource_.Get() != resource || fence_ || borrower_ != borrower)) ||
            peer_fence > completed || bytes < minimum ||
            bytes > capacity / 4)
            return false;
        const uint64_t end = resource_ ? offset_ : capacity;
        if (bytes > end)
            return false;
        const uint64_t offset = (end - bytes) & ~(alignment - 1);
        if (offset < used || offset < capacity - capacity / 4 || gpu > UINT64_MAX - offset ||
            (resource == scratch_lender_ && offset < independent_scratch_end_))
            return false;
        previous_offset_ = resource_ ? offset_ : 0;
        if (!resource_)
            resource_ = resource;
        offset_ = offset;
        borrower_ = borrower;
        output = {resource, offset, mapped + offset, gpu + offset};
        return true;
    }

    // Extend an unsubmitted texture loan for the same borrower. The pages
    // keep this range across multiple lists, independently of the texture.
    D3D12UploadSlice PrepareScratch(ID3D12Resource* resource, uint8_t* mapped, uint64_t gpu,
                                    uint64_t capacity, uint64_t used, unsigned borrower,
                                    uint64_t bytes) const noexcept {
        if (scratch_lender_ || !resource || resource != resource_.Get() || !mapped ||
            fence_ || borrower != borrower_ || !bytes || offset_ < bytes)
            return {};
        const auto start = (offset_ - bytes) & ~(uint64_t(D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) - 1);
        if (!start || start < used || offset_ > capacity || gpu > UINT64_MAX - offset_)
            return {};
        return {resource, start, mapped + start, gpu + start};
    }

    // Keep a primary allocation unit for the lender and its ordinary
    // texture-only quarter free. Neither range depends on a texture upload.
    struct IndependentScratch {
        D3D12UploadSlice range;
        uint64_t capacity = 0;
    };

    IndependentScratch PrepareIndependentScratch(ID3D12Resource* resource, uint8_t* mapped,
            uint64_t gpu, uint64_t capacity, uint64_t used, uint64_t peer_fence,
            uint64_t completed) const noexcept {
        constexpr uint64_t alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
        const auto end = (capacity - capacity / 4) & ~(alignment - 1);
        if (!resource || !mapped || scratch_lender_ || resource_ ||
            completed == UINT64_MAX || !peer_fence || peer_fence > completed ||
            used > alignment || end <= alignment || gpu > UINT64_MAX - end)
            return {};
        return {{resource, alignment, mapped + alignment, gpu + alignment}, end - alignment};
    }

    void PublishScratch(const D3D12UploadSlice& range, unsigned borrower,
                        uint64_t independent_capacity = 0) noexcept {
        scratch_lender_ = range.res;
        scratch_offset_ = range.off;
        scratch_borrower_ = borrower;
        independent_scratch_end_ = independent_capacity ? range.off + independent_capacity : 0;
    }

    void ReleaseScratch(unsigned borrower) noexcept {
        if (scratch_lender_ && borrower == scratch_borrower_) scratch_lender_ = nullptr;
    }

    // A rejected stage cancels its most recent reservation before recording a
    // copy. Earlier copies on the same list keep their reserved ranges.
    void Cancel(const D3D12UploadSlice& slice) noexcept {
        if (fence_ || !slice.res || slice.res != resource_.Get() || slice.off != offset_)
            return;
        offset_ = previous_offset_;
        previous_offset_ = 0;
        if (!offset_)
            resource_.Reset();
    }

    // Called only after the real queue accepts the submission signal.
    void Submitted(unsigned borrower, uint64_t fence) noexcept {
        if (resource_ && !fence_ && borrower == borrower_)
            fence_ = fence;
    }

    void Collect(uint64_t completed) noexcept {
        if (fence_ && completed != UINT64_MAX && fence_ <= completed) {
            resource_.Reset();
            fence_ = 0;
        }
    }
};

} // namespace temp_recomp
