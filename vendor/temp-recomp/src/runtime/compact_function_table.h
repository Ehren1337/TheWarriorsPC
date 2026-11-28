#pragma once
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace temp_recomp {

// Immutable after Reset: concurrent readers need no locks. Reset/Clear require
// exclusive ownership. Source mappings must remain stable during both passes.
// One presence bit per address, plus rank per64 addresses and only actual values.
// Duplicate addresses use the last mapping, including a null function value.
template<class Function>
class CompactFunctionTable {
public:
    template<class Range, class AddressOf, class FunctionOf>
    void Reset(uint32_t low, uint32_t high, const Range& mappings,
               AddressOf address_of, FunctionOf function_of) {
        if (high < low) throw std::invalid_argument("Invalid function address range");
        CompactFunctionTable next;
        next.low_ = low;
        next.high_ = high;
        const size_t words = size_t((uint64_t(high) - low + 63) / 64);
        next.bits_.assign(words, 0);
        for (const auto& entry : mappings) {
            uint32_t address = address_of(entry);
            if (address >= low && address < high) {
                uint32_t offset = address - low;
                next.bits_[offset / 64] |= uint64_t(1) << (offset % 64);
            }
        }
        uint32_t count = 0;
        for (uint64_t bits : next.bits_) count += uint32_t(std::popcount(bits));
        if (count <= std::numeric_limits<uint16_t>::max()) {
            next.FillRanks(next.narrow_ranks_);
        } else {
            next.FillRanks(next.ranks_);
        }
        next.functions_.resize(count);
        for (const auto& entry : mappings) {
            uint32_t address = address_of(entry);
            if (address >= low && address < high) {
                uint32_t offset = address - low;
                size_t word = offset / 64;
                uint64_t before = (uint64_t(1) << (offset % 64)) - 1;
                size_t index = next.Rank(word) + size_t(std::popcount(next.bits_[word] & before));
                next.functions_[index] = function_of(entry);
            }
        }
        Swap(next); // Allocation/input errors leave the previous table intact.
    }

    Function Find(uint32_t address) const noexcept {
        if (address < low_ || address >= high_) return Function{};
        uint32_t offset = address - low_;
        size_t word = offset / 64;
        uint64_t bit = uint64_t(1) << (offset % 64);
        uint64_t bits = bits_[word];
        if (!(bits & bit)) return Function{};
        return functions_[Rank(word) + size_t(std::popcount(bits & (bit - 1)))];
    }

    void Clear() noexcept { CompactFunctionTable empty; Swap(empty); }
    size_t AllocatedBytes() const noexcept {
        return bits_.capacity() * sizeof(uint64_t) + ranks_.capacity() * sizeof(uint32_t)
             + functions_.capacity() * sizeof(Function)
             + narrow_ranks_.capacity() * sizeof(uint16_t);
    }
    size_t Size() const noexcept { return functions_.size(); }

private:
    template<class RankType>
    void FillRanks(std::vector<RankType>& ranks) {
        ranks.resize(bits_.size());
        uint32_t count = 0;
        for (size_t i = 0; i < bits_.size(); ++i) {
            ranks[i] = static_cast<RankType>(count);
            count += uint32_t(std::popcount(bits_[i]));
        }
    }

    uint32_t Rank(size_t word) const noexcept {
        return narrow_ranks_.empty() ? ranks_[word] : narrow_ranks_[word];
    }

    void Swap(CompactFunctionTable& other) noexcept {
        std::swap(low_, other.low_);
        std::swap(high_, other.high_);
        bits_.swap(other.bits_);
        ranks_.swap(other.ranks_);
        narrow_ranks_.swap(other.narrow_ranks_);
        functions_.swap(other.functions_);
    }
    uint32_t low_ = 0, high_ = 0;
    std::vector<uint64_t> bits_;
    std::vector<uint32_t> ranks_;
    std::vector<Function> functions_;
    std::vector<uint16_t> narrow_ranks_;
};

} // namespace temp_recomp
