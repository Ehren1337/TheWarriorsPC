#pragma once

#include "indexed_call_writes.h"
#include "guest_backing_lease.h"
#include "guest_memory.h"
#include "physical_alias_span.h"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <utility>

namespace temp_recomp {

// One deferred guest output. The caller serializes its producer, observers
// and publication. The retained allocation prevents guest-address reuse
// during fallback, while the GPU draw owns its separate native allocation.
class IndexedOutputObserver {
public:
    static std::optional<IndexedOutputObserver> Capture(const mem::BackingLease& lease,
                                                        uint32_t address, uint32_t bytes) {
        const auto span = PhysicalAliasSpan::Make(mem::kContiguousBase, mem::kWriteCombineBase,
                                                 mem::kPhysicalSize, address, bytes);
        if (!span) return {};
        auto mapping = lease.PhysicalMappingToken(address, bytes);
        auto owner = lease.RetainPhysicalAllocation(address, bytes);
        const auto identity = owner.LiveIdentity(lease, address, bytes);
        if (!mapping || !identity) return {};
        return IndexedOutputObserver(*span, mapping, std::move(owner), identity, address, bytes);
    }

    IndexedOutputObserver(IndexedOutputObserver&&) = default;
    IndexedOutputObserver& operator=(IndexedOutputObserver&&) = delete;

    // Use before reading a packet header or before entering a read under the
    // backing lease. Ambiguous ranges require fallback as well.
    bool RequiresMaterialization(uint32_t address, uint64_t bytes) const noexcept {
        return state_ != State::Materialized && bytes &&
            span_.Compare(address, bytes) != PhysicalSpanRelation::Disjoint;
    }

    bool CanPublish(const mem::BackingLease& lease) const noexcept {
        return state_ == State::Pending && Live(lease);
    }

    // The immutable GPU bank must cover the entire deferred span and be backed
    // by the same live allocation. Either Xbox physical alias may name it.
    uint64_t PublishableBankIdentity(const mem::BackingLease& lease,uint32_t address,uint32_t bytes) const noexcept {
        const auto begin = mem::PhysicalFromVirtualInline(address);
        const auto pending = mem::PhysicalFromVirtualInline(address_);
        return begin <= pending && uint64_t(pending) + bytes_ <= uint64_t(begin) + bytes &&
            lease.PhysicalMappingToken(address, bytes) == mapping_ &&
            owner_.LiveIdentity(lease, address, bytes) == identity_ && CanPublish(lease) ? identity_ : 0;
    }

    // Use the actual flat x86 entry registers at the recognized call. The
    // result is valid under this lease and while the caller serializes guest
    // execution. It covers writes only. Materialize outside the lease.
    PhysicalSpanRelation CompareCallWrites(
        const mem::BackingLease& lease, const IndexedCallWrites& plan, uint32_t site, uint32_t callee,
        std::span<const uint32_t, 8> entry, uint32_t holder,
        std::span<const mem::PhysicalAllocationOwner> owners = {}) const {
        return CompareCallRanges(lease, plan, {}, {}, site, callee, entry, holder, owners);
    }

    // Check a complete footprint. Reads can observe pending output even if
    // every write misses it. A read of the holder alone is permitted.
    PhysicalSpanRelation CompareCallAccesses(
        const mem::BackingLease& lease, const IndexedCallAccesses& plan, uint32_t site, uint32_t callee,
        std::span<const uint32_t, 8> entry, uint32_t holder,
        std::span<const mem::PhysicalAllocationOwner> owners = {}, bool pushes_return = false) const {
        if (plan.reads.empty()) return PhysicalSpanRelation::Unknown;
        return CompareCallRanges(lease, plan.write_plan, plan.reads, plan.absolute_reads,
                                 site, callee, entry, holder, owners, pushes_return);
    }

    // Enter at the original guest call with no backing lease held. Unknown
    // calls must observe materialized bytes too. The original callee executes
    // with the caller's normal CPU state and outside the allocator lock.
    // A nested call during the CPU materializer is already on the original
    // path and follows that producer's ordinary reads and writes.
    template<class Materializer, class Original>
    void RunSourceCall(std::span<const IndexedCallAccesses> plans, uint32_t site, uint32_t callee,
                       std::span<const uint32_t, 8> entry, uint32_t holder,
                       std::span<const mem::PhysicalAllocationOwner> owners,
                       Materializer&& materialize, Original&& original, bool pushes_return = false) {
        if (state_ != State::Materialized && state_ != State::Materializing) {
            const auto found = std::find_if(plans.begin(), plans.end(), [&](const auto& plan) {
                return plan.write_plan.site == site && plan.write_plan.callee == callee;
            });
            auto relation = PhysicalSpanRelation::Unknown;
            if (found != plans.end()) {
                const mem::BackingLease lease;
                if (!found->reads.empty())
                    relation = CompareCallRanges(lease, found->write_plan, found->reads, found->absolute_reads,
                                                  site, callee, entry, holder, owners, pushes_return);
            }
            if (relation != PhysicalSpanRelation::Disjoint)
                Materialize(std::forward<Materializer>(materialize));
        }
        std::forward<Original>(original)();
    }

    // The original materializer may call guest helpers itself. A previous
    // failure still propagates through Materialize and prevents a later call.
    template<class Original>
    void MaterializeBeforeOpaqueCall(Original&& original) {
        if (state_ != State::Materializing)
            Materialize(std::forward<Original>(original));
    }

    // Call after releasing any caller-held backing lease. The original CPU
    // work must finish successfully before any reader can retry. A partial
    // failure cannot mark the range visible or admit a new GPU publication.
    template<class Original>
    bool Materialize(Original&& original) {
        if (state_ == State::Materialized) return false;
        if (state_ != State::Pending) {
            state_ = State::Failed;
            throw std::logic_error("Deferred indexed output materialization failed or reentered");
        }
        state_ = State::Materializing;
        try {
            CheckLive();
            std::forward<Original>(original)();
            CheckLive();
            if (state_ != State::Materializing)
                throw std::logic_error("Deferred indexed output lost materialization ownership");
            state_ = State::Materialized;
            owner_.Reset();
            return true;
        } catch (...) {
            state_ = State::Failed;
            throw;
        }
    }

private:
    PhysicalSpanRelation CompareCallRanges(
        const mem::BackingLease& lease, const IndexedCallWrites& plan,
        std::span<const IndexedRegisterRange> reads, std::span<const IndexedGuestRange> absolute_reads,
        uint32_t site, uint32_t callee,
        std::span<const uint32_t, 8> entry, uint32_t holder,
        std::span<const mem::PhysicalAllocationOwner> owners, bool pushes_return = false) const {
        using Relation = PhysicalSpanRelation;
        if (!site || !callee || site != plan.site || callee != plan.callee || plan.writes.empty() ||
            !CanPublish(lease))
            return Relation::Unknown;

        const auto mapped = [&](IndexedGuestRange range) {
            if (!lease.Contains(range.address, range.bytes)) return false;
            if (!PhysicalAliasSpan::Make(mem::kContiguousBase, mem::kWriteCombineBase,
                                         mem::kPhysicalSize, range.address, range.bytes))
                return true;
            if (owner_.LiveIdentity(lease, range.address, range.bytes)) return true;
            return std::any_of(owners.begin(), owners.end(), [&](const auto& owner) {
                return owner.LiveIdentity(lease, range.address, range.bytes) != 0;
            });
        };
        constexpr uint32_t holder_bytes = sizeof(uint32_t);
        const auto holder_relation = span_.Compare(holder, holder_bytes);
        if (holder_relation == Relation::Unknown || !mapped({holder, holder_bytes})) return Relation::Unknown;
        const auto physical_holder = PhysicalAliasSpan::Make(mem::kContiguousBase, mem::kWriteCombineBase,
                                                              mem::kPhysicalSize, holder, holder_bytes);
        bool overlap = holder_relation == Relation::Overlaps;
        const auto check_read = [&](IndexedGuestRange range) {
            const auto relation = span_.Compare(range.address, range.bytes);
            if (relation == Relation::Unknown || !mapped(range)) return false;
            overlap |= relation == Relation::Overlaps;
            return true;
        };
        for (const auto& read : reads) {
            const auto range = ResolveIndexedRange(read, entry);
            if (!range || !check_read(*range)) return Relation::Unknown;
        }
        for (const auto& read : absolute_reads)
            if (!check_read(read)) return Relation::Unknown;
        const auto check_write = [&](const IndexedRegisterWrite& write) {
            const auto range = ResolveIndexedWrite(write, entry);
            if (!range) return false;
            const auto relation = span_.Compare(range->address, range->bytes);
            if (relation == Relation::Unknown || !mapped(*range)) return false;
            const bool hits_holder = physical_holder
                ? physical_holder->Compare(range->address, range->bytes) == Relation::Overlaps
                : range->address < uint64_t(holder) + holder_bytes &&
                  uint64_t(range->address) + range->bytes > holder;
            overlap |= relation == Relation::Overlaps || hits_holder;
            return true;
        };
        if (pushes_return && !check_write({4, 0, sizeof(uint32_t)})) return Relation::Unknown;
        for (const auto& write : plan.writes)
            if (!check_write(write)) return Relation::Unknown;
        return overlap ? Relation::Overlaps : Relation::Disjoint;
    }
    enum class State { Pending, Materializing, Materialized, Failed };

    IndexedOutputObserver(PhysicalAliasSpan span, mem::BackingMapToken mapping,
                          mem::PhysicalAllocationOwner owner, uint64_t identity,
                          uint32_t address, uint32_t bytes) noexcept
        : span_(span), mapping_(mapping), owner_(std::move(owner)), identity_(identity),
          address_(address), bytes_(bytes) {}

    bool Live(const mem::BackingLease& lease) const noexcept {
        return lease.PhysicalMappingToken(address_, bytes_) == mapping_ &&
            owner_.LiveIdentity(lease, address_, bytes_) == identity_;
    }

    void CheckLive() const {
        const mem::BackingLease lease;
        if (!Live(lease)) throw std::logic_error("Deferred indexed output backing changed");
    }

    PhysicalAliasSpan span_;
    mem::BackingMapToken mapping_;
    mem::PhysicalAllocationOwner owner_;
    uint64_t identity_;
    uint32_t address_, bytes_;
    State state_ = State::Pending;
};

} // namespace temp_recomp
