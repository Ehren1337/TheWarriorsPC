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

public:
    // A lease always starts on D3D12's standard texture boundary. Compact
    // texture footprints can use the same lease with a smaller alignment.
    static constexpr bool SupportsAlignment(uint64_t alignment) noexcept {
        return alignment && !(alignment & (alignment - 1)) && alignment <= D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    }

    uint64_t Limit(ID3D12Resource* resource, uint64_t capacity) const noexcept {
        return resource && resource == resource_.Get() ? offset_ : capacity;
    }

    bool Borrow(ID3D12Resource* resource, uint8_t* mapped, uint64_t gpu,
                uint64_t capacity, uint64_t used, uint64_t peer_fence,
                uint64_t completed, unsigned borrower, uint64_t bytes,
                D3D12UploadSlice& output,
                uint64_t minimum = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) noexcept {
        constexpr uint64_t alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
        if (!resource || !mapped || completed == UINT64_MAX || !bytes ||
            (resource_ && (resource_.Get() != resource || fence_ || borrower_ != borrower)) ||
            peer_fence > completed || bytes < minimum ||
            bytes > capacity / 4)
            return false;
        const uint64_t end = resource_ ? offset_ : capacity;
        if (bytes > end)
            return false;
        const uint64_t offset = (end - bytes) & ~(alignment - 1);
        if (offset < used || offset < capacity - capacity / 4 || gpu > UINT64_MAX - offset)
            return false;
        previous_offset_ = resource_ ? offset_ : 0;
        if (!resource_)
            resource_ = resource;
        offset_ = offset;
        borrower_ = borrower;
        output = {resource, offset, mapped + offset, gpu + offset};
        return true;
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
