#pragma once

#include "guest_backing_lease.h"
#include "host_write_exclusion.h"
#include <span>

namespace mem {

// Synchronous publication within an already held guest execution capture.
// The callback must finish the described stores without guest calls or locks.
bool TryPublishCapturedPhysical(const BackingLease& backing,
                               const temp_recomp::HostWriteExclusion::CaptureLease& capture,
                               uint32_t destination, uint32_t bytes,
                               void (*publish)(void*) noexcept, void* context) noexcept;

struct PhysicalWriteRange {
    uint32_t start, bytes;
};

// Nonempty canonical physical ranges must lie inside one live allocation.
// The observer authorizes the written pages in both views.
bool TryPublishObservedPhysical(const BackingLease& backing,
                               const temp_recomp::HostWriteExclusion::CaptureLease& capture,
                               std::span<const PhysicalWriteRange> destinations,
                               void (*publish)(void*) noexcept, void* context) noexcept;

}  // namespace mem
