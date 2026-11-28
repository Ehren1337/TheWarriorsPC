#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace temp_recomp {

// This table is published before guest threads start. Reset builds a separate
// table so a failed initialization cannot partially change a live index.
class ContinuationAddresses {
    static constexpr uint32_t kPageShift = 12;
    static constexpr uint32_t kPageMask = (1u << kPageShift) - 1;

    uint32_t first_ = 0;
    uint32_t length_ = 0;
    bool dense_ = false;
    std::vector<uint64_t> bits_;
    std::vector<uint32_t> addresses_;

    static constexpr size_t Words(uint64_t flags) noexcept { return (flags + 63) / 64; }

    void SetFlag(uint32_t index) noexcept {
        bits_[index / 64] |= uint64_t(1) << (index % 64);
    }

    bool Flag(uint32_t index) const noexcept {
        return (bits_[index / 64] & (uint64_t(1) << (index % 64))) != 0;
    }

public:
    void Reset(uint32_t low, uint32_t high, std::span<const uint32_t> addresses) {
        if (high < low) throw std::invalid_argument("Invalid continuation address range");
        uint32_t first = high, last = low;
        size_t count = 0;
        for (const uint32_t address : addresses) {
            if (address < low || address >= high) continue;
            first = std::min(first, address);
            last = std::max(last, address);
            ++count;
        }
        ContinuationAddresses next;
        if (count) {
            const uint32_t aligned_first = first & ~kPageMask;
            const size_t dense_words = Words(uint64_t(last) - first + 1);
            const size_t page_words = Words(((last - aligned_first) >> kPageShift) + 1);
            next.dense_ = count >= (dense_words - page_words) * (sizeof(uint64_t) / sizeof(uint32_t));
            next.first_ = next.dense_ ? first : aligned_first;
            next.length_ = last - next.first_ + 1;
            next.bits_.resize(next.dense_ ? dense_words : page_words);
            if (!next.dense_) next.addresses_.reserve(count);
            for (const uint32_t address : addresses) {
                if (address < low || address >= high) continue;
                const uint32_t offset = address - next.first_;
                next.SetFlag(next.dense_ ? offset : offset >> kPageShift);
                if (!next.dense_) next.addresses_.push_back(address);
            }
            std::sort(next.addresses_.begin(), next.addresses_.end());
        }
        *this = std::move(next);
    }

    bool Contains(uint32_t address) const noexcept {
        const uint32_t offset = address - first_;
        if (offset >= length_) return false;
        if (dense_) return Flag(offset);
        return Flag(offset >> kPageShift) &&
               std::binary_search(addresses_.begin(), addresses_.end(), address);
    }

    size_t AllocatedBytes() const noexcept {
        return bits_.capacity() * sizeof(uint64_t) + addresses_.capacity() * sizeof(uint32_t);
    }
};

} // namespace temp_recomp
