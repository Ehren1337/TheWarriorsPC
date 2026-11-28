#pragma once

#include "native_geometry/input.h"

#include <bit>
#include <cstddef>

namespace temp_recomp {

// The caller initializes the key to zero. Inactive registers remain untouched.
inline void PackPipelineVertexElements(uint32_t (&destination)[16], uint16_t registers,
                                       const std::array<gpu::VertexElement, 16>& elements) noexcept {
    static_assert(std::endian::native == std::endian::little);
    static_assert(sizeof(gpu::VertexElement) == sizeof(uint32_t));
    static_assert(offsetof(gpu::VertexElement, format) == 0 && offsetof(gpu::VertexElement, buffer) == 1 &&
                  offsetof(gpu::VertexElement, offset) == 2);
    for (unsigned active = registers; active; active &= active - 1) {
        const auto slot = std::countr_zero(active);
        destination[slot] = std::bit_cast<uint32_t>(elements[slot]);
    }
}

} // namespace temp_recomp
