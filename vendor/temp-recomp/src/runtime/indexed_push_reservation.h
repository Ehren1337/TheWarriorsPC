#pragma once

#include <cstdint>

namespace temp_recomp {

// A recognized writer compares cursor+advance against limit+slack. The
// original may write through the threshold into headroom. Require live
// backing for the complete write, not just for the compared addresses.
// This only proves that this reservation can avoid the original refill.
template<class Ring>
bool CanKeepIndexedPushReservation(uint32_t cursor, uint32_t limit, uint64_t advance,
                                   uint32_t slack, uint32_t write_size, Ring&& ring) {
    if (!cursor || !limit || !write_size || advance > UINT32_MAX ||
        ((cursor | limit | advance | slack | write_size) & 3u))
        return false;
    const uint64_t compared_limit = uint64_t(limit) + slack;
    return compared_limit <= UINT32_MAX && uint64_t(cursor) + advance < compared_limit &&
        uint64_t(cursor) + write_size <= UINT32_MAX && ring(cursor, write_size);
}

} // namespace temp_recomp
