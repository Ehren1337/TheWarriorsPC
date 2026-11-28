#pragma once

#include <cstdint>

namespace temp_recomp {

// Resolve a guest physical offset to its cached alias. Addresses outside the
// physical window already use the caller's guest address space.
constexpr uint32_t GuestPhysicalToVirtual(uint32_t address, uint32_t cached_base,
                                         uint32_t physical_size) noexcept {
    return address < physical_size ? cached_base | address : address;
}

} // namespace temp_recomp
