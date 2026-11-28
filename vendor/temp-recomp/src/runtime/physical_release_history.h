#pragma once

#include <array>
#include <cstdint>

namespace temp_recomp {

// The allocator lock serializes these operations. Only logical releases or
// a remap can replace a live allocation. Refuse witnesses past the horizon.
class PhysicalReleaseHistory {
public:
    uint64_t Observe() const noexcept {
        return generation_ == UINT64_MAX ? 0 : generation_;
    }

    void Reset() noexcept {
        if (generation_ != UINT64_MAX) ++generation_;
        first_valid_ = generation_;
    }

    void Release(uint32_t base) noexcept {
        if (generation_ == UINT64_MAX) return;
        recent_[generation_ % recent_.size()] = base;
        ++generation_;
    }

    bool Current(uint64_t observed, uint32_t base) const noexcept {
        if (generation_ == UINT64_MAX || observed < first_valid_ ||
            observed > generation_ || generation_ - observed > recent_.size()) return false;
        for (auto sequence = observed; sequence != generation_; ++sequence) {
            if (recent_[sequence % recent_.size()] == base) return false;
        }
        return true;
    }

private:
    std::array<uint32_t, 32> recent_{};
    uint64_t generation_ = 1, first_valid_ = 1;
};

} // namespace temp_recomp