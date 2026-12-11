// Adapted from the project's XboxXBERecomp memory manager. See vendor/licenses/XboxXBERecomp/LICENSE.
#pragma once

#include "guest_image_reservation.h"

namespace temp_recomp {

struct GuestVirtualRegion {
    uint32_t base, alloc_base, alloc_protect, size, state, protect, type;
};

// Owns the Xbox user address range and the guest-visible page metadata.
// Callers serialize access and supply the host's commit and decommit operations.
class GuestVirtualMemory {
public:
    static constexpr uint32_t kPage = 0x1000;
    static constexpr uint32_t kCommit = 0x1000, kReserve = 0x2000, kRelease = 0x8000, kTopDown = 0x100000;

    GuestVirtualMemory(uint32_t low, uint32_t high) : low_(low), high_(high) {}

    void Init() { ranges_.Init(low_, high_ - low_); }

    template<class Commit, class Decommit>
    bool ReserveImage(uint32_t base, uint32_t size, Commit&& commit, Decommit&& decommit) {
        const auto extent = PlanGuestImageReservation(base, size, low_, high_);
        return extent && ReserveGuestImage(*extent, ranges_, reservations_, commit, decommit);
    }

    template<class Commit>
    uint32_t Allocate(uint32_t& base, uint32_t& size, uint32_t flags, uint32_t protect, Commit&& commit) {
        if (!size) return kInvalidParameter;
        const bool backed = flags & kCommit;
        if ((flags & kReserve) || (!base && backed)) {
            uint32_t address;
            uint32_t bytes;
            if (base) {
                const auto extent = PlanGuestImageReservation(base, size, low_, high_);
                if (!extent || !ranges_.AllocateAt(extent->start, extent->bytes)) return kConflict;
                address = extent->start;
                bytes = extent->bytes;
            } else {
                constexpr uint32_t granularity = 0x10000;
                const uint64_t rounded = RoundEnd(size, granularity);
                if (rounded > high_ - low_) return kNoMemory;
                bytes = static_cast<uint32_t>(rounded);
                address = ranges_.Alloc(bytes, granularity, low_, high_ - 1, flags & kTopDown);
                if (!address) return kNoMemory;
            }
            const uint32_t status = PublishReservation(address, bytes, protect, backed, commit);
            if (!status) {
                base = address;
                size = bytes;
            }
            return status;
        }
        if (!backed) return 0;

        const auto reservation = Containing(base);
        if (reservation == reservations_.end()) return kInvalidPageProtection;
        const auto start = reservation->first;
        auto& region = reservation->second;
        const uint32_t first = PageBase(base);
        const uint64_t end = RoundEnd(uint64_t(base) + size, kPage);
        if (end > uint64_t(start) + region.size) return kConflict;
        const auto bytes = static_cast<uint32_t>(end - first);
        if (!commit(first, bytes)) return kNoMemory;
        SetPages(region, start, first, bytes, true);
        base = first;
        size = bytes;
        return 0;
    }

    template<class Decommit>
    uint32_t Free(uint32_t& base, uint32_t& size, uint32_t flags, Decommit&& decommit) {
        const auto reservation = Containing(base);
        if (reservation == reservations_.end()) return kMemoryNotAllocated;
        const auto start = reservation->first;
        auto& region = reservation->second;
        if (flags & kRelease) {
            const uint32_t bytes = region.size;
            if (!ranges_.ReleaseIf(start, bytes, [&] { return decommit(start, bytes); })) return kUnsuccessful;
            reservations_.erase(reservation);
            base = start;
            size = bytes;
            return 0;
        }
        const uint32_t first = PageBase(base);
        const uint64_t limit = uint64_t(start) + region.size;
        const uint64_t end = size ? RoundEnd(uint64_t(base) + size, kPage) : limit;
        if (end > limit) return kConflict;
        const auto bytes = static_cast<uint32_t>(end - first);
        if (!decommit(first, bytes)) return kUnsuccessful;
        SetPages(region, start, first, bytes, false);
        base = first;
        size = bytes;
        return 0;
    }

    bool Query(uint32_t address, GuestVirtualRegion& out) const {
        const auto next = reservations_.upper_bound(address);
        const auto reservation = Containing(address, next);
        if (reservation == reservations_.end()) {
            const uint32_t base = PageBase(address);
            const uint32_t upper = next == reservations_.end() ? high_ : next->first;
            out = {base, 0, 0, upper > base ? upper - base : kPage, 0x10000, 1, 0};  // MEM_FREE, PAGE_NOACCESS
            return address < high_;
        }
        const uint32_t start = reservation->first;
        const auto& region = reservation->second;
        const auto page = (address - start) / kPage;
        const auto run = region.commit.RunFrom(page);
        out = {start + page * kPage, start, region.protect, run.pages * kPage,
               run.committed ? kCommit : kReserve, run.committed ? region.protect : 0, 0x20000};  // MEM_PRIVATE
        return true;
    }

    uint32_t AllocationSize(uint32_t address) const {
        const auto reservation = Containing(address, reservations_.upper_bound(address));
        return reservation == reservations_.end() ? 0 : reservation->second.size - (address - reservation->first);
    }

    bool ContainsImage(uint32_t address, uint32_t bytes) const {
        const auto reservation = Containing(address, reservations_.upper_bound(address));
        return bytes && reservation != reservations_.end() && reservation->second.image &&
               uint64_t(address) + bytes <= uint64_t(reservation->first) + reservation->second.size;
    }

    bool ContainsReservation(uint32_t address, uint32_t bytes) const {
        const auto reservation = Containing(address, reservations_.upper_bound(address));
        return bytes && reservation != reservations_.end() &&
               uint64_t(address) + bytes <= uint64_t(reservation->first) + reservation->second.size;
    }

    uint32_t CommittedPages() const noexcept {
        uint32_t pages = 0;
        for (const auto& [start, region] : reservations_) pages += region.commit.Committed();
        return pages;
    }

private:
    using Reservations = std::map<uint32_t, GuestVirtualReservation>;
    static constexpr uint32_t kUnsuccessful = 0xC0000001, kInvalidParameter = 0xC000000D,
        kNoMemory = 0xC0000017, kConflict = 0xC0000018, kInvalidPageProtection = 0xC0000045,
        kMemoryNotAllocated = 0xC000009F;

    static uint64_t RoundEnd(uint64_t end, uint32_t alignment) {
        return (end + alignment - 1) & ~uint64_t(alignment - 1);
    }

    static uint32_t PageBase(uint32_t address) { return address & ~(kPage - 1); }

    Reservations::iterator Containing(uint32_t address) {
        return FindContaining(reservations_, address, reservations_.upper_bound(address));
    }

    Reservations::const_iterator Containing(uint32_t address, Reservations::const_iterator next) const {
        return FindContaining(reservations_, address, next);
    }

    template<class Map, class Iterator>
    static Iterator FindContaining(Map& reservations, uint32_t address, Iterator next) {
        if (next == reservations.begin()) return reservations.end();
        --next;
        return address - next->first < next->second.size ? next : reservations.end();
    }

    static void SetPages(GuestVirtualReservation& region, uint32_t start, uint32_t first, uint32_t bytes, bool backed) {
        if (!region.commit.Set((first - start) / kPage, bytes / kPage, backed))
            throw std::logic_error("Virtual reservation page range exceeds its bounds");
    }

    template<class Commit>
    uint32_t PublishReservation(uint32_t address, uint32_t bytes, uint32_t protect, bool backed, Commit&& commit) {
        auto reservation = reservations_.end();
        try {
            const auto [entry, inserted] = reservations_.emplace(address, GuestVirtualReservation{
                bytes, protect, ReservationPages(bytes / kPage, backed)});
            if (!inserted) throw std::logic_error("Guest virtual reservation already allocated");
            reservation = entry;
            if (backed && !commit(address, bytes)) {
                reservations_.erase(reservation);
                ranges_.Free(address);
                return kNoMemory;
            }
            ranges_.Forget(address);
            return 0;
        } catch (...) {
            if (reservation != reservations_.end()) reservations_.erase(reservation);
            ranges_.Free(address);
            throw;
        }
    }

    uint32_t low_, high_;
    AddressRanges ranges_;
    Reservations reservations_;
};

} // namespace temp_recomp
