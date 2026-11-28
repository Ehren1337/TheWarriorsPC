#pragma once

#include <bit>
#include <cstdint>

namespace temp_recomp {

// Source spans and current values both use the Xbox declaration's slot order.
template<class Visit>
void VisitNativeVertexSlots(uint16_t mask, Visit&& visit) {
    for (unsigned remaining = mask; remaining; remaining &= remaining - 1)
        visit(unsigned(std::countr_zero(remaining)));
}

} // namespace temp_recomp
