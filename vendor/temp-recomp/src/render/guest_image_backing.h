#pragma once

#include "../runtime/physical_allocation_lifetime.h"
#include <cstdlib>
#include <cstring>
#include <stdexcept>

namespace temp_recomp {

inline bool ReleasedInlineTexturesEnabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("TEMP_RECOMP_RELEASED_INLINE_TEXTURES");
        if (!value || !std::strcmp(value, "1")) return true;
        if (!std::strcmp(value, "0")) return false;
        throw std::invalid_argument("TEMP_RECOMP_RELEASED_INLINE_TEXTURES must be 0 or 1");
    }();
    return enabled;
}

// Implemented by readers whose immutable snapshot was captured under the
// guest allocator lock. Other image readers have no release information.
class GuestImageBacking {
public:
    virtual ~GuestImageBacking() = default;
    virtual std::shared_ptr<const PhysicalAllocationLifetime> AllocationLifetime() const noexcept = 0;
};

}  // namespace temp_recomp
