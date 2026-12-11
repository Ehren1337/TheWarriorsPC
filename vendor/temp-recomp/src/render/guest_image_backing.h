#pragma once

#include "../runtime/physical_allocation_lifetime.h"
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace temp_recomp {

// Implemented by readers whose immutable snapshot was captured under the
// guest allocator lock. Other image readers have no release information.
class GuestImageBacking {
public:
    virtual ~GuestImageBacking() = default;
    virtual std::shared_ptr<const PhysicalAllocationLifetime> AllocationLifetime() const noexcept = 0;
};

}  // namespace temp_recomp
