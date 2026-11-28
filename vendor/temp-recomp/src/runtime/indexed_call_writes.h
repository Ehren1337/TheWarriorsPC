#pragma once

#include <cstdint>
#include <optional>
#include <span>

namespace temp_recomp {

// Register numbers use x86 encoding order. Offsets are relative to the
// callee's entry registers, including ESP after the original return push.
struct IndexedRegisterRange {
    uint8_t reg;
    int32_t displacement;
    uint32_t bytes;
};

using IndexedRegisterWrite = IndexedRegisterRange;

struct IndexedCallWrites {
    uint32_t site, callee;
    std::span<const IndexedRegisterWrite> writes;
};

struct IndexedGuestRange {
    uint32_t address, bytes;
};

struct IndexedCallAccesses {
    IndexedCallWrites write_plan;
    std::span<const IndexedRegisterRange> reads;
    std::span<const IndexedGuestRange> absolute_reads{};
};

inline std::optional<IndexedGuestRange> ResolveIndexedRange(
    const IndexedRegisterRange& range, std::span<const uint32_t, 8> entry) noexcept {
    if (range.reg >= entry.size() || !range.bytes) return {};
    const int64_t begin = int64_t(entry[range.reg]) + range.displacement;
    if (begin < 0 || begin > UINT32_MAX || begin + range.bytes > (int64_t(1) << 32))
        return {};
    return IndexedGuestRange{uint32_t(begin), range.bytes};
}

inline std::optional<IndexedGuestRange> ResolveIndexedWrite(
    const IndexedRegisterWrite& write, std::span<const uint32_t, 8> entry) noexcept {
    return ResolveIndexedRange(write, entry);
}

} // namespace temp_recomp
