#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <span>

namespace temp_recomp {

struct QueuedSurfaceBacking {
    uint32_t address;
    std::span<const uint8_t> bytes;
};

// The allocator may provide an owner for the captured copy spans. Standalone
// renderers with caller-owned memory do not need the guest allocator service.
using QueuedSurfaceCopyOwner = std::shared_ptr<const void>;
using RetainQueuedSurfaceCopy = QueuedSurfaceCopyOwner (*)(QueuedSurfaceBacking source, QueuedSurfaceBacking destination);
inline std::atomic<RetainQueuedSurfaceCopy> retain_queued_surface_copy{nullptr};

} // namespace temp_recomp
