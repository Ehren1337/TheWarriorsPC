#pragma once

#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace temp_recomp {

struct D3D12PhysicalAddress {
    uint32_t allocation_id = 0;
    bool can_reclaim = false;
};

// Optional legacy guest address access. Native surface and image views supply
// their own bounded memory and can leave these services empty. The aperture
// slot and any allocator callbacks outlive the renderer. The guest runtime
// retains responsibility for mapped ranges and backing lifetime.
struct D3D12GuestMemory {
    uint8_t* const* aperture = nullptr;
    uint32_t (*resolve_physical)(uint32_t) = nullptr;
    D3D12PhysicalAddress (*physical_address)(uint32_t) = nullptr;
    uint32_t (*allocation_size)(uint32_t) = nullptr;

    uint8_t* Map(uint32_t address) const {
        auto* base = aperture ? *aperture : nullptr;
        if (!base) throw std::logic_error("D3D12 legacy guest aperture is unavailable");
        return base + address;
    }

    bool Matches(uint32_t address, const void* bytes) const noexcept {
        const auto* base = aperture ? *aperture : nullptr;
        const auto start = reinterpret_cast<uintptr_t>(base);
        const auto pointer = reinterpret_cast<uintptr_t>(bytes);
        return base && pointer >= start && pointer - start == address;
    }

    uint32_t Read32(uint32_t address) const {
        uint32_t result;
        std::memcpy(&result, Map(address), sizeof(result));
        return result;
    }

    uint32_t ResolvePhysical(uint32_t address) const {
        if (!resolve_physical) throw std::logic_error("D3D12 legacy physical mapping is unavailable");
        return resolve_physical(address);
    }

    D3D12PhysicalAddress PhysicalAddress(uint32_t address) const {
        return physical_address ? physical_address(address) : D3D12PhysicalAddress{};
    }

    uint32_t AllocationSize(uint32_t allocation_id) const {
        return allocation_size ? allocation_size(allocation_id) : 0;
    }
};

} // namespace temp_recomp

