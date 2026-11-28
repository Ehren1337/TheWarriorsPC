/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#pragma once
#include <algorithm>
#include <cstdint>

namespace mem {

constexpr uint32_t kPage = 0x1000;
constexpr uint32_t kUserLow = 0x00010000;
constexpr uint32_t kUserHigh = 0x7FFE0000;
constexpr uint32_t kContiguousBase = 0x80000000;  // guest VA = kContiguousBase | physical
constexpr uint32_t kPhysicalSize = 64u << 20;
constexpr uint32_t kWriteCombineBase = 0xF0000000;
constexpr uint32_t kKernelDataBase = 0x80000000;   // first physical megabyte holds kernel variables
constexpr uint32_t kKernelDataSize = 0x00100000;
constexpr uint32_t kSystemBase = 0xB0000000;       // pool, system memory, thread blocks
constexpr uint32_t kSystemSize = 0x10000000;
constexpr uint32_t kStackBase = 0xD0000000;
constexpr uint32_t kStackSize = 0x10000000;

// Compare the physical portions of two linear ranges that use opposite RAM views.
constexpr bool GuestRamAliasesOverlap(uint32_t first, uint32_t second, uint32_t bytes) noexcept {
    const auto overlaps = [bytes](uint64_t cached, uint64_t combined) {
        constexpr uint64_t cached_end = uint64_t(kContiguousBase) + kPhysicalSize;
        constexpr uint64_t combined_end = uint64_t(kWriteCombineBase) + kPhysicalSize;
        const uint64_t cached_start = (std::max)(cached, uint64_t(kContiguousBase));
        const uint64_t combined_start = (std::max)(combined, uint64_t(kWriteCombineBase));
        const uint64_t cached_stop = (std::min)(cached + bytes, cached_end);
        const uint64_t combined_stop = (std::min)(combined + bytes, combined_end);
        if (cached_start >= cached_stop || combined_start >= combined_stop) return false;
        return cached_start - kContiguousBase < combined_stop - kWriteCombineBase &&
               combined_start - kWriteCombineBase < cached_stop - kContiguousBase;
    };
    return overlaps(first, second) || overlaps(second, first);
}

// Live mapping and committed-page queries supplied by the host allocator.
uint8_t* Base();
bool IsCommitted(uint32_t va);

}  // namespace mem
