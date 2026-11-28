#pragma once

#include <atomic>
#include <cstdint>

namespace temp_recomp {

namespace physical_reclamation_detail {
inline std::atomic<uint64_t> epoch{0};
}

// Publish after the allocator has reclaimed the backing, never while it is
// pending and an existing consumer may still use it.
inline void PublishPhysicalReclamation() noexcept {
    physical_reclamation_detail::epoch.fetch_add(1, std::memory_order_release);
}

inline uint64_t PhysicalReclamationEpoch() noexcept {
    return physical_reclamation_detail::epoch.load(std::memory_order_acquire);
}

} // namespace temp_recomp
