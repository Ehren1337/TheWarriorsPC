// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#include "native_byte_sum.h"

#include "../guest_backing_lease.h"
#include "../guest_memory_layout.h"
#include "../../profiling/native_trace.h"

#include <cstdlib>
#include <cstring>
#include <numeric>

namespace kernel {

bool TryNativeByteSum(uint8_t* base, uint32_t& cursor, uint32_t& total,
                      uint32_t& remaining, uint32_t& value, uint32_t& carry) {
    static const bool enabled = [] {
        const auto* setting = std::getenv("TEMP_RECOMP_NATIVE_BYTE_SUM");
        return setting && std::strcmp(setting, "1") == 0;
    }();
    if (!enabled) return false;
    TEMP_XBE_ZONE("Native byte checksum request");
    TEMP_XBE_ZONE_ID(remaining);
    constexpr uint32_t min_bytes = 256;
    constexpr uint32_t max_bytes = mem::kPhysicalSize;
    if (!base || remaining < min_bytes || remaining > max_bytes ||
        uint64_t(cursor) + remaining > UINT32_MAX)
        return false;

    // Keep the entire read committed and accessible. A failed check leaves
    // registers and flags untouched for the original instruction sequence.
    const mem::BackingLease lease;
    if (lease.MappingToken().base != base) return false;
    // For either physical view, require an owned allocation and the
    // existing read/write permission proof for the whole span.
    if (!lease.AllowsCommittedPrivate(cursor, remaining, false) &&
        (!lease.ObservePhysicalAllocation(cursor, remaining) || !lease.AllowsPhysicalWrite(cursor, remaining)))
        return false;

    {
        TEMP_XBE_ZONE("Native guest byte checksum");
        TEMP_XBE_ZONE_ID(remaining);
        const auto* start = base + cursor;
        const auto* end = start + remaining;
        // Unsigned addition wraps exactly as the guest accumulator does. Keep
        // the final byte separately to retain the carry from the last ADD.
        const uint32_t prefix = std::accumulate(start, end - 1, total);
        const uint32_t last = end[-1];
        const uint32_t sum = prefix + last;
        value = last;
        carry = sum < last;
        total = sum;
        cursor += remaining;
        remaining = 0;
    }
    return true;
}

} // namespace kernel
