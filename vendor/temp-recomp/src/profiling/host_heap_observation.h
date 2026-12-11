// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include <windows.h>

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>

namespace temp_recomp {

inline std::array<uint64_t, 2> HostHeapObservationFrames() noexcept {
    const auto* value = std::getenv("TEMP_RECOMP_HOST_HEAP_FRAMES");
    if (!value) return {};
    uint64_t first = 0, second = 0;
    const auto* end = value + std::strlen(value);
    const auto left = std::from_chars(value, end, first);
    if (left.ec != std::errc{} || left.ptr == end || *left.ptr != ',') return {};
    const auto right = std::from_chars(left.ptr + 1, end, second);
    if (right.ec != std::errc{} || right.ptr != end || !first || first >= second) return {};
    return {first, second};
}

struct HostHeapAllocation {
    uintptr_t base;
    size_t extent, committed, blocks, payload;
};

struct HostHeapObservation {
    size_t entries = 0, unclassified = 0;
    DWORD status = ERROR_SUCCESS;
};

// Report large committed private allocations at an opt-in startup checkpoint.
// The observer reads address-space metadata only and groups split regions by
// allocation base. Residency can be joined separately at a later frame.
template<class Report>
void ObserveLargeHostAllocations(size_t minimum_bytes, Report report) {
    uintptr_t allocation = 0;
    size_t committed = 0;
    for (uintptr_t cursor = 0;;) {
        MEMORY_BASIC_INFORMATION region{};
        if (!VirtualQuery(reinterpret_cast<void*>(cursor), &region, sizeof(region))) break;
        const auto base = reinterpret_cast<uintptr_t>(region.AllocationBase);
        if (base != allocation) {
            if (committed >= minimum_bytes && committed) report(allocation, committed);
            allocation = base;
            committed = 0;
        }
        if (region.Type == MEM_PRIVATE && region.State == MEM_COMMIT)
            committed += region.RegionSize;
        const auto start = reinterpret_cast<uintptr_t>(region.BaseAddress);
        if (!region.RegionSize || region.RegionSize > UINTPTR_MAX - start || start + region.RegionSize <= cursor)
            break;
        cursor = start + region.RegionSize;
    }
    if (committed >= minimum_bytes && committed) report(allocation, committed);
}

class HostHeapSizeHistogram {
    struct Bucket { size_t blocks = 0, bytes = 0; };
    static constexpr size_t kExact = 1024;
    static constexpr unsigned kShift = 10;
    static constexpr unsigned kBits = std::numeric_limits<size_t>::digits;
    std::array<Bucket, kExact + kBits - kShift> buckets_{};

public:
    void Count(size_t bytes) noexcept {
        if (!bytes) return;
        const size_t index = bytes <= kExact ? bytes - 1 :
            kExact + std::bit_width(bytes - 1) - kShift - 1;
        auto& bucket = buckets_[index];
        ++bucket.blocks;
        bucket.bytes += bytes;
    }

    template<class Report>
    void ForEach(Report report) const {
        for (size_t index = 0; index < buckets_.size(); ++index) {
            const auto& bucket = buckets_[index];
            if (!bucket.blocks) continue;
            if (index < kExact) {
                report(index + 1, index + 1, bucket.blocks, bucket.bytes);
                continue;
            }
            const auto shift = unsigned(index - kExact) + kShift;
            const size_t lower = (size_t{1} << shift) + 1;
            const size_t upper = shift + 1 == kBits ? std::numeric_limits<size_t>::max() : size_t{1} << (shift + 1);
            report(lower, upper, bucket.blocks, bucket.bytes);
        }
    }
};

// The heap walker takes a bounded copy of allocation metadata. Region
// grouping, virtual memory queries and reporting run after HeapUnlock.
template<class Report>
HostHeapObservation ObserveDefaultHostHeap(Report report, HostHeapSizeHistogram* histogram = nullptr) {
    struct Span { uintptr_t address; size_t bytes; };
    constexpr size_t limit = 262144;
    const auto release = [](Span* spans) { if (spans) VirtualFree(spans, 0, MEM_RELEASE); };
    std::unique_ptr<Span, decltype(release)> storage(static_cast<Span*>(
        VirtualAlloc(nullptr, limit * sizeof(Span), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)), release);
    if (!storage) return {0, 0, GetLastError()};

    LARGE_INTEGER start{}, tick{}, frequency{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0)
        return {0, 0, ERROR_NOT_SUPPORTED};
    auto heap = GetProcessHeap();
    if (!heap || !HeapLock(heap)) return {0, 0, GetLastError()};

    QueryPerformanceCounter(&start);
    const auto spans = storage.get();
    PROCESS_HEAP_ENTRY entry{};
    HostHeapObservation result;
    result.status = ERROR_MORE_DATA;
    for (size_t steps = 0; steps < limit; ++steps) {
        if (steps % 512 == 0) {
            QueryPerformanceCounter(&tick);
            if (tick.QuadPart - start.QuadPart >= frequency.QuadPart / 25) {
                result.status = ERROR_TIMEOUT;
                break;
            }
        }
        if (!HeapWalk(heap, &entry)) {
            result.status = GetLastError();
            break;
        }
        if ((entry.wFlags & PROCESS_HEAP_ENTRY_BUSY) && entry.cbData)
            spans[result.entries++] = {reinterpret_cast<uintptr_t>(entry.lpData), entry.cbData};
    }
    if (!HeapUnlock(heap)) result.status = GetLastError();
    if (result.status != ERROR_NO_MORE_ITEMS) return result;

    if (histogram) {
        *histogram = {};
        for (size_t i = 0; i < result.entries; ++i) histogram->Count(spans[i].bytes);
    }
    std::sort(spans, spans + result.entries, [](const Span& a, const Span& b) {
        return a.address < b.address;
    });
    for (size_t i = 0; i < result.entries;) {
        MEMORY_BASIC_INFORMATION first{};
        if (!VirtualQuery(reinterpret_cast<void*>(spans[i].address), &first, sizeof(first)) ||
            first.Type != MEM_PRIVATE || first.State != MEM_COMMIT) {
            ++i;
            ++result.unclassified;
            continue;
        }
        const auto base = reinterpret_cast<uintptr_t>(first.AllocationBase);
        auto end = base;
        HostHeapAllocation allocation{base, 0, 0, 0, 0};
        MEMORY_BASIC_INFORMATION part{};
        while (VirtualQuery(reinterpret_cast<void*>(end), &part, sizeof(part)) &&
               part.AllocationBase == first.AllocationBase && part.RegionSize &&
               reinterpret_cast<uintptr_t>(part.BaseAddress) == end && part.RegionSize <= UINTPTR_MAX - end) {
            end += part.RegionSize;
            if (part.State == MEM_COMMIT) allocation.committed += part.RegionSize;
        }
        if (end <= spans[i].address) {
            ++i;
            ++result.unclassified;
            continue;
        }
        allocation.extent = end - base;
        while (i < result.entries && spans[i].address < end) {
            const auto& span = spans[i++];
            if (span.bytes > end - span.address) {
                ++result.unclassified;
                continue;
            }
            ++allocation.blocks;
            allocation.payload += span.bytes;
        }
        report(allocation);
    }
    result.status = ERROR_SUCCESS;
    return result;
}

} // namespace temp_recomp
