#pragma once
#include <algorithm>
#include <cstdint>

namespace temp_recomp {
// Earlier compatibility-stream writes must become visible before a direct
// native update. Callbacks own storage, marking, synchronization and conversion.
// This helper owns no addresses, buffers, state or GPU objects.
template<class Drain, class Store>
void WriteOrderedConstantVectors(uint32_t first, uint32_t count, uint32_t limit,
                                Drain drain, Store store) {
    drain();
    const uint32_t available = first < limit ? std::min(count, limit - first) : 0;
    for (uint32_t i = 0; i < available; ++i) store(first + i, i);
}
// Copy one bounded contiguous range, then adjust each written vector. Callbacks
// own storage, dirty publication and any per-vector conversion. Copy must read
// disjoint source storage; adjustment may modify only its indicated vector.
// No guest addresses, source encodings, allocation or renderer dependency.
template<class Copy, class Adjust>
uint32_t WriteConstantVectorRange(uint32_t first, uint32_t count, uint32_t limit,
                                 Copy copy, Adjust adjust) {
    const uint32_t available = first < limit ? std::min(count, limit - first) : 0;
    if (!available) return 0;
    copy(first, available);
    for (uint32_t i = 0; i < available; ++i) adjust(first + i);
    return available;
}
}
