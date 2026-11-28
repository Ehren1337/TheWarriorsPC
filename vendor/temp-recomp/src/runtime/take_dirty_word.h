#pragma once

#include <atomic>
#include <cstdint>

namespace temp_recomp {

// The snapshot keeps any mark set after the empty observation on its source.
// Its existing second acquire read includes late marks without consuming them.
inline uint64_t TakeDirtyWord(std::atomic<uint64_t>& word) noexcept {
    if (!word.load(std::memory_order_acquire)) return 0;
    return word.exchange(0, std::memory_order_acquire);
}

} // namespace temp_recomp
