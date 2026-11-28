#pragma once

#include "../runtime/physical_allocation_lifetime.h"
#include <cstddef>
#include <cstdint>
#include <utility>

namespace temp_recomp {

// A cache record may be eligible only for a direct view of the entire image
// within an allocation observed at the exact backing base.
class SampledTextureBacking {
public:
    bool Attach(uint32_t canonical_base, size_t bytes, uint32_t allocation_bytes) noexcept {
        base_ = 0;
        bytes_ = 0;
        generation_.reset();
        if (!canonical_base || !bytes || bytes > allocation_bytes) return false;
        base_ = canonical_base;
        bytes_ = static_cast<uint32_t>(bytes);
        return true;
    }

    void SetGeneration(std::shared_ptr<const PhysicalAllocationLifetime> generation) noexcept {
        if (Tracked()) generation_ = std::move(generation);
    }

    void CheckSource(bool same_guest_pointer, size_t bytes) noexcept {
        if (!same_guest_pointer || bytes != bytes_) {
            base_ = 0;
            bytes_ = 0;
            generation_.reset();
        }
    }

    const auto& Generation() const noexcept { return generation_; }

    bool Tracked() const noexcept { return base_ != 0; }
    bool Reclaimed() const noexcept { return generation_ && generation_->Reclaimed(); }
    bool HasLiveGeneration() const noexcept { return generation_ && !generation_->Released(); }

    template<class FindAllocation>
    bool Released(FindAllocation&& find) const {
        return generation_ ? generation_->Reclaimed() : base_ && !find(base_);
    }

private:
    uint32_t base_ = 0;
    uint32_t bytes_ = 0;
    std::shared_ptr<const PhysicalAllocationLifetime> generation_;
};

}  // namespace temp_recomp
