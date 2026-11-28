#pragma once

// The epoch registry from the bundled texture adapter retains its existing
// terms. The indexes accelerate reads of that exact registry.

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace temp_recomp {

class DirtyImageEpochs {
    using EpochMap = std::unordered_map<uint32_t, std::atomic<uint64_t>>;
public:
    void Mark(uint32_t address) {
        std::lock_guard lock(mutex_);
        auto it = epochs_.try_emplace(address, 0).first;
        it->second.store(++epoch_, std::memory_order_release);

        const unsigned bit = Index(address);
        auto& slot = recent_[bit % recent_.size()];
        const auto* entry = &*it;
        if (slot.load(std::memory_order_relaxed) != entry)
            slot.store(entry, std::memory_order_release);
        auto& word = known_[bit / 64];
        const uint64_t mask = UINT64_C(1) << (bit % 64);
        const uint64_t previous = word.load(std::memory_order_relaxed);
        if (!(previous & mask))
            word.store(previous | mask, std::memory_order_release);
    }

    uint64_t Read(uint32_t address) const {
        const unsigned bit = Index(address);
        const uint64_t seen = known_[bit / 64].load(std::memory_order_acquire);
        // A set bit may belong to a different address.
        if (!(seen & (UINT64_C(1) << (bit % 64)))) return 0;
        const auto* entry = recent_[bit % recent_.size()].load(std::memory_order_acquire);
        if (entry && entry->first == address)
            return entry->second.load(std::memory_order_acquire);
        return ReadExact(address);
    }

    uint64_t ReadExact(uint32_t address) const {
        std::lock_guard lock(mutex_);
        const auto at = epochs_.find(address);
        return at == epochs_.end() ? 0 : at->second.load(std::memory_order_relaxed);
    }

private:
    static constexpr unsigned Index(uint32_t address) noexcept {
        // Surface and texture addresses often share the same low alignment bits.
        return uint32_t(address * 0x9e3779b1u) >> 18;
    }

    mutable std::mutex mutex_;
    EpochMap epochs_;
    // Entries are never erased and references survive unordered_map rehashes.
    // After publication, the reader touches only the immutable key and atomic
    // epoch. A colliding slot falls back to the existing exact lookup.
    std::array<std::atomic<const EpochMap::value_type*>, 64> recent_{};
    uint64_t epoch_ = 1;
    std::array<std::atomic<uint64_t>, 256> known_{};
};

} // namespace temp_recomp
