#pragma once

#include <cstdint>

namespace temp_recomp {

// Optional capability for an already published native fence. The serialized
// queue producer owns the wait. This cannot submit commands, acknowledge a
// presentation, or service guest callbacks.
class BoundGpuWorkWait {
public:
    virtual ~BoundGpuWorkWait() = default;
    virtual bool WaitForBoundGpuWork(uint64_t native_fence) = 0;
};

} // namespace temp_recomp
