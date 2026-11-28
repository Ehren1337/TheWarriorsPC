#pragma once

#include <cstdint>
#include <unordered_set>

namespace temp_recomp {

// Producer-side target writes awaiting a readback. All 32-bit identities,
// including zero, are valid members of the pending set.
class RenderTargetWrites {
public:
    void Mark(uint32_t address) {
        if (recent_ == address) return;
        pending_.insert(address);
        recent_ = address;
    }

    bool Pending(uint32_t address) const {
        return recent_ == address || pending_.contains(address);
    }

    void Clear(uint32_t address) {
        pending_.erase(address);
        if (recent_ == address) recent_ = UINT64_MAX;
    }

    void ClearRange(uint32_t first, uint32_t bytes) noexcept {
        const auto contains = [&](uint64_t address) {
            return address >= first && address - first < bytes;
        };
        std::erase_if(pending_, contains);
        if (contains(recent_)) recent_ = UINT64_MAX;
    }

private:
    std::unordered_set<uint32_t> pending_;
    uint64_t recent_ = UINT64_MAX;
};

} // namespace temp_recomp
