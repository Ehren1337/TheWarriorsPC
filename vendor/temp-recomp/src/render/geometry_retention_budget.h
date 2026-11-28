#pragma once

#include <cstddef>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

// Extracted from vendor/xbox-xbe-recomp/runtime/gpu/geometry_resource.h.
// The existing license terms for this implementation carry forward.
namespace temp_recomp {

struct GeometryBacking {
    std::shared_ptr<const void> owner;
    std::size_t bytes = 0;
};

// Charge an allocation once while any of its slices are cached. Callers still
// own the resources and handle GPU retirement.
class GeometryRetentionBudget {
    struct Allocation {
        std::weak_ptr<const void> owner;
        std::size_t bytes = 0;
        std::size_t users = 0;
    };

    std::vector<Allocation> allocations_;
    std::size_t used_ = 0;
    std::size_t base_ = 0;
    std::size_t limit_ = 0;

    static bool SameOwner(const std::weak_ptr<const void>& a,
                          const std::shared_ptr<const void>& b) noexcept {
        return !a.owner_before(b) && !b.owner_before(a);
    }

public:
    GeometryRetentionBudget(std::size_t limit, std::size_t fixed_metadata, std::size_t allocations)
        : limit_(limit) {
        if (!allocations || allocations > limit / sizeof(Allocation)) {
            throw std::invalid_argument("Geometry retention slot budget");
        }
        allocations_.reserve(allocations);
        const auto metadata = allocations_.capacity() * sizeof(Allocation);
        if (fixed_metadata > limit || metadata > limit - fixed_metadata) {
            throw std::invalid_argument("Geometry retention metadata budget");
        }
        base_ = used_ = fixed_metadata + metadata;
    }

    bool Retain(const GeometryBacking& backing, std::size_t private_bytes) {
        if (bool(backing.owner) != bool(backing.owner.use_count()) ||
            bool(backing.owner) != bool(backing.bytes) || private_bytes > limit_ - used_) {
            return false;
        }
        for (auto& allocation : allocations_) {
            if (!SameOwner(allocation.owner, backing.owner)) continue;
            if (allocation.bytes != backing.bytes ||
                allocation.users == std::numeric_limits<std::size_t>::max()) return false;
            used_ += private_bytes;
            ++allocation.users;
            return true;
        }
        if (backing.owner) {
            if (allocations_.size() == allocations_.capacity() ||
                backing.bytes > limit_ - used_ - private_bytes) {
                return false;
            }
            allocations_.push_back({backing.owner, backing.bytes, 1});
            used_ += backing.bytes;
        }
        used_ += private_bytes;
        return true;
    }

    void Release(const GeometryBacking& backing, std::size_t private_bytes) noexcept {
        if (private_bytes > used_ - base_ ||
            bool(backing.owner) != bool(backing.owner.use_count()) ||
            bool(backing.owner) != bool(backing.bytes)) {
            std::terminate();
        }
        used_ -= private_bytes;
        if (!backing.owner) return;
        for (std::size_t index = 0; index < allocations_.size(); ++index) {
            auto& allocation = allocations_[index];
            if (!SameOwner(allocation.owner, backing.owner)) continue;
            if (allocation.bytes != backing.bytes || !allocation.users) std::terminate();
            if (!--allocation.users) {
                used_ -= allocation.bytes;
                if (index + 1 != allocations_.size()) allocation = std::move(allocations_.back());
                allocations_.pop_back();
            }
            return;
        }
        std::terminate();
    }

    std::size_t Bytes() const noexcept { return used_; }
    std::size_t BaseBytes() const noexcept { return base_; }
    std::size_t AllocationCount() const noexcept { return allocations_.size(); }
};

} // namespace temp_recomp
