// Extracted from XboxXBERecomp runtime/kernel/memory.cpp.
// SPDX-License-Identifier: MIT
//
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <stdexcept>
#include <utility>

namespace temp_recomp {

// First fit within a set of guest address ranges. Callers serialize access.
class AddressRanges {
    using Map = std::map<uint32_t, uint32_t>;

public:
    AddressRanges() = default;
    AddressRanges(const AddressRanges&) = delete;
    AddressRanges& operator=(const AddressRanges&) = delete;

    void Init(uint32_t start, uint32_t size) { free_[start] = size; }

    void Remove(uint32_t start, uint32_t size) {
        const auto it = FreeRange(free_, start, size);
        if (it != free_.end()) Carve(it, start, size);
    }

    bool AllocateAt(uint32_t start, uint32_t size) {
        if (!size) return false;
        const auto it = FreeRange(free_, start, size);
        if (it == free_.end()) return false;
        Take(it, start, size);
        return true;
    }

    uint32_t Alloc(uint32_t size, uint32_t align, uint32_t lo, uint32_t hi, bool top_down) {
        if (!align) align = 1;
        if (top_down) {
            for (auto it = free_.rbegin(); it != free_.rend(); ++it) {
                const uint64_t end = std::min<uint64_t>(uint64_t(it->first) + it->second, uint64_t(hi) + 1);
                if (end < size) continue;
                const uint64_t address = (end - size) & ~uint64_t(align - 1);
                if (address < it->first || address < lo) continue;
                Take(std::prev(it.base()), uint32_t(address), size);
                return uint32_t(address);
            }
            return 0;
        }
        for (auto it = free_.begin(); it != free_.end(); ++it) {
            uint64_t address = std::max<uint64_t>(it->first, lo);
            address = (address + align - 1) & ~uint64_t(align - 1);
            if (address + size <= uint64_t(it->first) + it->second && address + size - 1 <= hi) {
                Take(it, uint32_t(address), size);
                return uint32_t(address);
            }
        }
        return 0;
    }

    bool IsFree(uint32_t start, uint32_t size) const { return FreeRange(free_, start, size) != free_.end(); }

    bool Free(uint32_t address, uint32_t* size_out = nullptr) noexcept {
        const auto it = used_.find(address);
        if (it == used_.end()) return false;
        const uint32_t size = it->second;
        auto inserted = free_.insert(used_.extract(it));
        if (!inserted.inserted) {
            used_.insert(std::move(inserted.node));
            return false;
        }
        used_bytes_ -= size;
        if (size_out) *size_out = size;
        Coalesce(inserted.position);
        return true;
    }

    void Release(uint32_t address, uint32_t size) {
        Coalesce(free_.emplace(address, size).first);
    }

    // A neighboring free node can absorb the returned extent after backing
    // releases. Isolated extents still need a node before the backing call,
    // so an allocation failure cannot leave a decommitted reservation in use.
    template<class ReleaseBacking>
    bool ReleaseIf(uint32_t address, uint32_t size, ReleaseBacking&& release_backing) {
        // Small free lists cover releases at the edges of active allocations.
        // Keep the existing insertion path for fragmented address spaces.
        if (free_.size() <= 2) {
            const auto next = free_.lower_bound(address);
            if (next != free_.end() && next->first == address)
                throw std::logic_error("Address range is already free");

            const auto previous = next == free_.begin() ? free_.end() : std::prev(next);
            const bool joins_previous = previous != free_.end() &&
                uint64_t(previous->first) + previous->second == address;
            const bool joins_next = next != free_.end() && uint64_t(address) + size == next->first;
            if (joins_previous || joins_next) {
                if (!release_backing()) return false;
                if (joins_previous) {
                    previous->second += size;
                    if (joins_next) {
                        previous->second += next->second;
                        free_.erase(next);
                    }
                } else {
                    MoveFreeStart(next, address, size + next->second);
                }
                return true;
            }
        }
        const auto [range, inserted] = free_.emplace(address, size);
        if (!inserted) throw std::logic_error("Address range is already free");
        try {
            if (release_backing()) {
                Coalesce(range);
                return true;
            }
        } catch (...) {
            free_.erase(range);
            throw;
        }
        free_.erase(range);
        return false;
    }

    bool Containing(uint32_t address, uint32_t bytes, uint32_t& base, uint32_t& extent) const {
        if (!bytes) return false;
        auto it = used_.upper_bound(address);
        if (it == used_.begin()) return false;
        --it;
        if (uint64_t(address) + bytes > uint64_t(it->first) + it->second) return false;
        base = it->first;
        extent = it->second;
        return true;
    }

    void Forget(uint32_t address) {
        const auto it = used_.find(address);
        if (it == used_.end()) return;
        used_bytes_ -= it->second;
        used_.erase(it);
    }

    uint32_t SizeOf(uint32_t address) const {
        const auto it = used_.find(address);
        return it == used_.end() ? 0 : it->second;
    }

    uint64_t Used() const noexcept { return used_bytes_; }

private:
    template<class RangeMap>
    static auto FreeRange(RangeMap& ranges, uint32_t start, uint32_t size) -> decltype(ranges.begin()) {
        auto it = ranges.upper_bound(start);
        if (it == ranges.begin()) return ranges.end();
        --it;
        return uint64_t(start) + size <= uint64_t(it->first) + it->second ? it : ranges.end();
    }

    void Carve(Map::iterator range, uint32_t start, uint32_t size) {
        const uint64_t end = uint64_t(start) + size;
        const uint64_t range_end = uint64_t(range->first) + range->second;
        const uint32_t right = uint32_t(range_end - end);
        if (start > range->first) {
            if (right) free_.emplace(uint32_t(end), right);
            range->second = start - range->first;
        } else if (right) {
            MoveFreeStart(range, uint32_t(end), right);
        } else {
            free_.erase(range);
        }
    }

    void MoveFreeStart(Map::iterator range, uint32_t start, uint32_t size) {
        const auto next = std::next(range);
        auto node = free_.extract(range);
        node.key() = start;
        node.mapped() = size;
        free_.insert(next, std::move(node));
    }

    void Take(Map::iterator range, uint32_t address, uint32_t size) {
        if (address == range->first && size == range->second) {
            auto inserted = used_.insert(free_.extract(range));
            if (!inserted.inserted) {
                free_.insert(std::move(inserted.node));
                throw std::logic_error("Address range is already allocated");
            }
        } else {
            const auto [allocation, inserted] = used_.emplace(address, size);
            if (!inserted) throw std::logic_error("Address range is already allocated");
            try {
                Carve(range, address, size);
            } catch (...) {
                used_.erase(allocation);
                throw;
            }
        }
        used_bytes_ += size;
    }

    void Coalesce(Map::iterator range) noexcept {
        const auto next = std::next(range);
        if (next != free_.end() && range->first + range->second == next->first) {
            range->second += next->second;
            free_.erase(next);
        }
        if (range != free_.begin()) {
            const auto prev = std::prev(range);
            if (prev->first + prev->second == range->first) {
                prev->second += range->second;
                free_.erase(range);
            }
        }
    }

    Map free_;
    Map used_;
    uint64_t used_bytes_ = 0;
};

} // namespace temp_recomp
