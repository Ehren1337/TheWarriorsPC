// Adapted from the project's XboxXBERecomp memory manager. See vendor/licenses/XboxXBERecomp/LICENSE.
#pragma once

#include "address_ranges.h"
#include "reservation_pages.h"

#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>

namespace temp_recomp {

struct GuestVirtualReservation {
    uint32_t size;
    uint32_t protect;
    ReservationPages commit;
    bool image = false;
};

struct GuestImageExtent {
    uint32_t start;
    uint32_t bytes;
};

inline std::optional<GuestImageExtent> PlanGuestImageReservation(uint32_t base, uint32_t size,
                                                                uint32_t user_low, uint32_t user_high) {
    constexpr uint32_t allocation_mask = 0xffff;
    const uint32_t start = base & ~allocation_mask;
    const uint64_t end = (uint64_t(base) + size + allocation_mask) & ~uint64_t(allocation_mask);
    if (!size || start < user_low || end > user_high) return std::nullopt;
    return GuestImageExtent{start, static_cast<uint32_t>(end - start)};
}

// The caller holds the address-space lock and supplies the backing operations.
// A refused host commit leaves the range available for the same image to retry.
template<class Commit, class Decommit>
bool ReserveGuestImage(GuestImageExtent extent, AddressRanges& free,
                       std::map<uint32_t, GuestVirtualReservation>& reserved,
                       Commit&& commit, Decommit&& decommit) {
    constexpr uint32_t page_bytes = 0x1000;
    constexpr uint32_t read_write = 4;
    const auto [start, bytes] = extent;
    if (!free.IsFree(start, bytes)) return false;

    auto [entry, inserted] = reserved.emplace(start, GuestVirtualReservation{
        bytes, read_write, ReservationPages(bytes / page_bytes, true), true});
    if (!inserted) return false;

    bool backed = false;
    try {
        backed = commit(start, bytes);
        if (backed) {
            free.Remove(start, bytes);
            return true;
        }
    } catch (...) {
        reserved.erase(entry);
        if (backed && !decommit(start, bytes))
            throw std::runtime_error("Could not roll back guest image backing");
        throw;
    }
    reserved.erase(entry);
    return false;
}

} // namespace temp_recomp
