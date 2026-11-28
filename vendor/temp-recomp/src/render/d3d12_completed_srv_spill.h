#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace temp_recomp {

// Select a fence-completed overflow heap from an inactive frame on the same
// device. The caller serializes heap ownership and publishes the destination
// before removing the old reference. Abandoned requests leave it intact.
class D3D12CompletedSrvSpill {
    using Heap = Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>;
    using Pages = std::vector<Heap>;
    Pages* donor_ = nullptr;
    std::size_t index_ = 0;

public:
    bool Find(Pages& donor, uint64_t submitted, uint64_t completed,
              uint32_t count, Heap& selected) noexcept {
        if (donor_ || !submitted || completed == UINT64_MAX || completed < submitted ||
            !count || selected)
            return false;
        for (std::size_t index = donor.size(); index > 0;) {
            --index;
            const auto& heap = donor[index];
            if (heap && heap->GetDesc().NumDescriptors == count) {
                donor_ = &donor;
                index_ = index;
                selected = heap;
                return true;
            }
        }
        return false;
    }

    void Commit() noexcept {
        if (!donor_) return;
        donor_->erase(donor_->begin() + static_cast<Pages::difference_type>(index_));
        donor_ = nullptr;
    }
};

} // namespace temp_recomp
