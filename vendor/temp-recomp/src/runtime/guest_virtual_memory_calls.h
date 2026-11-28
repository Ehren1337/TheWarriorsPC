#pragma once

#include <cstdint>

namespace temp_recomp::virtual_memory {

// Guest addresses refer to the original Xbox kernel argument and result slots.
uint32_t Allocate(uint32_t base_address, uint32_t size_address, uint32_t flags, uint32_t protect);
uint32_t Free(uint32_t base_address, uint32_t size_address, uint32_t flags);
uint32_t Protect(uint32_t base_address, uint32_t size_address, uint32_t protect, uint32_t previous_address);
uint32_t Query(uint32_t address, uint32_t result_address);

} // namespace temp_recomp::virtual_memory
