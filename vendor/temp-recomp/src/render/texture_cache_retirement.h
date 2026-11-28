#pragma once

#include "../runtime/physical_allocation_lifetime.h"

namespace temp_recomp {

// Cache removal can happen after the preceding submission owns its references.
// Pending-release backing can still be read by work ordered before reclamation.
inline bool RetireTextureCacheEntry(uint64_t present, uint64_t last_use,
                                    uint64_t idle_frames, uint64_t sweep_frames,
                                    bool cold, const PhysicalAllocationLifetime* backing) noexcept {
    if (last_use >= present) return false;
    const auto age = present - last_use;
    if (age >= sweep_frames && backing && backing->Reclaimed()) return true;
    return age > idle_frames && (cold || (backing && backing->Released()));
}

} // namespace temp_recomp

