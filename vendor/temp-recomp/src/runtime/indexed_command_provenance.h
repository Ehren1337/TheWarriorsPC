#pragma once

#include "guest_backing_lease.h"
#include "guest_memory.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <new>
#include <span>
#include <system_error>

namespace temp_recomp {

struct IndexedCommandExtent {
    uint64_t scope;
    uint32_t begin, end, primitive;
};

inline uint64_t NextIndexedCommandSerial() noexcept {
    static std::atomic<uint64_t> serial{0};
    auto old = serial.load(std::memory_order_relaxed);
    while (old != UINT64_MAX) {
        if (serial.compare_exchange_weak(old, old + 1, std::memory_order_relaxed)) return old + 1;
    }
    return 0;
}

// Record only the consecutive, standard element commands that the parser
// actually accepted. A partial Walk keeps this state with its index batch.
class IndexedCommandTracker {
public:
    void Begin(uint64_t scope, uint32_t header, uint32_t primitive) noexcept {
        scope_ = header && !(header & 3u) && header <= UINT32_MAX - 8 ? scope : 0;
        begin_ = header;
        next_ = scope_ ? header + 8 : 0;
        primitive_ = primitive;
        has_elements_ = false;
    }

    void Append(uint64_t scope, uint32_t header, uint32_t method, uint32_t words) noexcept {
        if (!scope_ || scope != scope_ || header != next_ || words > 2047 ||
            (method != 0x1800 && method != 0x1808) ||
            uint64_t(header) + 4 + words * 4 > UINT32_MAX) {
            scope_ = 0;
            return;
        }
        next_ = header + 4 + words * 4;
        has_elements_ |= words != 0;
    }

    IndexedCommandExtent Close(uint64_t scope, uint32_t header) const noexcept {
        if (!scope_ || scope != scope_ || header != next_ ||
            !has_elements_ || next_ > UINT32_MAX - 8) return {};
        return {scope_, begin_, next_ + 8, primitive_};
    }

private:
    uint64_t scope_ = 0;
    uint32_t begin_ = 0, next_ = 0, primitive_ = 0;
    bool has_elements_ = false;
};

// Range offsets are from the writer's retained physical ring allocation.
// First/count refer to the immutable index words already owned by the
// publisher. The publisher keeps both spans alive for this synchronous scope.
struct IndexedPublishedCommand {
    uint32_t begin, end, primitive, first, count;
};

class IndexedCommandPublicationScope {
public:
    // This bounded callback must not reenter the guest or source parser.
    using Accepted = void (*)(void*, const IndexedPublishedCommand&) noexcept;

    IndexedCommandPublicationScope(uint32_t ring, uint32_t bytes,
        std::span<const IndexedPublishedCommand> commands, std::span<const uint16_t> indices,
        Accepted accepted, void* context) :
        previous_(active_), commands_(commands), indices_(indices), accepted_(accepted), context_(context) {
        try {
            Attach(ring, bytes);
        } catch (const std::system_error&) {
            // Optional admission must not stop the original command writer.
        }
        active_ = this;
    }

    IndexedCommandPublicationScope(const IndexedCommandPublicationScope&) = delete;
    IndexedCommandPublicationScope& operator=(const IndexedCommandPublicationScope&) = delete;
    ~IndexedCommandPublicationScope() { active_ = previous_; }

    static IndexedCommandPublicationScope* Current() noexcept {
        return active_ && active_->serial_ ? active_ : nullptr;
    }
    uint64_t Serial() const noexcept { return serial_; }

    // The caller holds the backing lease and the parser's owned index words.
    // A match does not advance the publication or call its observer.
    const IndexedPublishedCommand* Match(const mem::BackingLease& lease, IndexedCommandExtent extent,
                                         std::span<const uint16_t> actual) const noexcept {
        if (Current() != this || extent.scope != serial_ || !extent.begin || extent.end <= extent.begin)
            return nullptr;
        const uint32_t size = extent.end - extent.begin;
        const uint32_t physical = mem::PhysicalFromVirtualInline(extent.begin);
        if (physical < physical_) return nullptr;
        const uint32_t offset = physical - physical_;
        const auto command = std::lower_bound(commands_.begin() + next_, commands_.end(), offset,
            [](const IndexedPublishedCommand& row, uint32_t at) { return row.begin < at; });
        if (command == commands_.end() || command->begin != offset || command->end - offset != size ||
            command->primitive != extent.primitive || actual.size() != command->count ||
            !std::equal(actual.begin(), actual.end(), indices_.begin() + command->first)) return nullptr;
        return mapping_ == lease.PhysicalMappingToken(extent.begin, size) &&
            allocation_ == owner_.LiveIdentity(lease, extent.begin, size) ? &*command : nullptr;
    }

    // Confirm only after the renderer accepts the original draw.
    bool Confirm(IndexedCommandExtent extent, std::span<const uint16_t> actual) noexcept {
        const IndexedPublishedCommand* command;
        try {
            const mem::BackingLease lease;
            command = Match(lease, extent, actual);
        } catch (const std::system_error&) {
            return false;
        }
        if (!command) return false;
        next_ = size_t(command - commands_.data()) + 1;
        if (accepted_) accepted_(context_, *command);
        return true;
    }

private:
    void Attach(uint32_t ring, uint32_t bytes) {
        if (commands_.empty() || indices_.empty()) return;
        uint32_t last = 0;
        for (const auto& command : commands_) {
            if (((command.begin | command.end) & 3u) || command.begin < last ||
                command.end <= command.begin || command.end - command.begin < 24 || command.end > bytes ||
                !command.primitive || command.primitive > 10 || !command.count ||
                uint64_t(command.first) + command.count > indices_.size()) return;
            last = command.end;
        }
        const mem::BackingLease lease;
        mapping_ = lease.PhysicalMappingToken(ring, bytes);
        if (!mapping_) return;
        try {
            owner_ = lease.RetainPhysicalAllocation(ring, bytes);
        } catch (const std::bad_alloc&) {
            return;
        }
        allocation_ = owner_.LiveIdentity(lease, ring, bytes);
        physical_ = mem::PhysicalFromVirtualInline(ring);
        if (allocation_) serial_ = NextIndexedCommandSerial();
    }

    inline static thread_local IndexedCommandPublicationScope* active_ = nullptr;
    IndexedCommandPublicationScope* previous_;
    std::span<const IndexedPublishedCommand> commands_;
    std::span<const uint16_t> indices_;
    Accepted accepted_;
    void* context_;
    mem::PhysicalAllocationOwner owner_;
    mem::BackingMapToken mapping_;
    uint64_t allocation_ = 0, serial_ = 0;
    uint32_t physical_ = 0;
    size_t next_ = 0;
};

} // namespace temp_recomp
