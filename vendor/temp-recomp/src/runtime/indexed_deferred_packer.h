#pragma once

#include "indexed_packer_snapshot.h"
#include "deferred_access_observer.h"

#include <atomic>
#include <memory>

namespace temp_recomp {

namespace indexed_packer_detail { template<bool> struct CanonicalPacker; }
class IndexedDeferredPacker;

// Associate both admission domains with one physical output. The allocator
// lease protects the owner and its contents. An observer checks the fast flag
// after joining either domain, so it cannot miss a concurrent initial capture.
class IndexedDeferredPublication {
public:
    IndexedDeferredPublication() noexcept = default;
    IndexedDeferredPublication(const IndexedDeferredPublication&) = delete;
    IndexedDeferredPublication& operator=(const IndexedDeferredPublication&) = delete;
    // The attached domains have been stopped before destroying their hook.
    ~IndexedDeferredPublication() { Materialize(); }

    const DeferredAccessObserver& Observer() const noexcept { return observer_; }

    std::shared_ptr<const IndexedDeferredPacker> Current(const mem::BackingLease& lease) const noexcept {
        return lease.Held() ? current_ : nullptr;
    }

    bool RequiresMaterialization(uint32_t address, uint64_t bytes) const noexcept {
        const uint64_t pending = pending_.load(std::memory_order_acquire);
        if (!pending || !bytes) return false;
        const auto omitted = PhysicalAliasSpan::Make(mem::kContiguousBase, mem::kWriteCombineBase,
            mem::kPhysicalSize, uint32_t(pending), uint32_t(pending >> 32));
        return !omitted || omitted->Compare(address, bytes) != PhysicalSpanRelation::Disjoint;
    }

    bool CanKeepForCall(const IndexedCallAccesses& plan, uint32_t site, uint32_t callee,
                        std::span<const uint32_t, 8> entry, uint32_t holder,
                        std::span<const mem::PhysicalAllocationOwner> owners) const;

    bool Materialize();

private:
    template<bool> friend struct indexed_packer_detail::CanonicalPacker;

    void Publish(std::shared_ptr<IndexedDeferredPacker> owner) noexcept;

    // Changes atomically with publication. Known-disjoint guard sites need no allocator lock.
    static_assert(std::atomic<uint64_t>::is_always_lock_free);
    std::atomic<uint64_t> pending_{0};
    std::shared_ptr<IndexedDeferredPacker> current_;
    const DeferredAccessObserver observer_{[](void* context) noexcept {
        static_cast<IndexedDeferredPublication*>(context)->Materialize();
    }, this};
};

// Immutable pack input and one live allocation own the missing vertex bytes.
// Readers can resolve the work from any thread without executing the guest
// continuation or accessing its original CPU context.
class IndexedDeferredPacker {
public:
    IndexedDeferredPacker(const IndexedDeferredPacker&) = delete;
    IndexedDeferredPacker& operator=(const IndexedDeferredPacker&) = delete;

    const IndexedPackerSnapshot& Snapshot() const noexcept { return packet_; }
    const IndexedPackerBindingRecipe& Recipe() const noexcept { return recipe_; }
    const IndexedBankBinding& Bank() const noexcept { return bank_; }

    bool Pending(const mem::BackingLease& lease) const noexcept {
        return output_.CanPublish(lease);
    }
    uint64_t BankIdentity(const mem::BackingLease& lease, uint32_t bytes) const noexcept {
        return output_.PublishableBankIdentity(lease, bank_.data, bytes);
    }

    // The continuation may legitimately write rows that were never missing.
    // A GPU view freezes them too, so recheck any such rows in this draw.
    bool RetainedRowsMatch(const mem::BackingLease& lease, uint32_t minimum, uint32_t maximum) const noexcept {
        if (minimum>maximum || maximum>=bank_.count || !Pending(lease)) return false;
        const auto input=packet_.GpuInput();
        const auto stride=recipe_.bank.vertex_stride;
        const auto size=uint64_t(bank_.count)*stride;
        if (!stride || stride>256 || !size || size>UINT32_MAX) return false;
        const auto bytes=uint32_t(size);
        const auto mapping=lease.PhysicalMappingToken(bank_.data,bytes);
        const auto packet=packet_.Packet();
        if (!mapping || !packet || !BankIdentity(lease,bytes)) return false;
        const auto* bank=mapping.base+bank_.data;
        if (minimum<input.leading) {
            const uint32_t end=std::min(maximum+1,input.leading);
            const uint32_t offset=minimum*stride;
            if (std::memcmp(bank+offset,packet->data()+packet_.PrefixSource()+offset,
                            size_t(end-minimum)*stride)) return false;
        }
        std::array<uint8_t,256> row;
        const auto packed=std::span(row).first(stride);
        for (uint32_t vertex=std::max(minimum,input.leading+rows_); vertex<=maximum; ++vertex)
            if (!packet_.ReadPackedRow(vertex,packed) || std::memcmp(bank+size_t(vertex)*stride,row.data(),stride))
                return false;
        return true;
    }

private:
    friend class IndexedDeferredPublication;
    template<bool> friend struct indexed_packer_detail::CanonicalPacker;

    IndexedDeferredPacker(const IndexedPackerBindingRecipe& recipe, IndexedPackerCall& call, IndexedPackerSnapshot packet,
                          uint32_t omitted_rows, uint32_t stride) noexcept
        : recipe_(recipe), bank_(call.bank), packet_(std::move(packet)), output_(std::move(call.output)),
          address_(call.append.address), rows_(omitted_rows), bytes_(omitted_rows * stride) {
        bank_.count = call.append.first_vertex + call.append.vertex_count;
    }

    bool Materialize(const mem::BackingLease& lease) {
        // A retired bank must never receive rows from an older generation.
        if (!Pending(lease)) return false;
        return output_.Materialize([&] {
            auto* const buffer = const_cast<uint8_t*>(lease.PhysicalMappingToken(address_, bytes_).base);
            if (!buffer || !packet_.PackPrefix({buffer + address_, bytes_}, rows_))
                throw std::logic_error("Deferred indexed rows differ from the captured bank extent");
        });
    }

    const IndexedPackerBindingRecipe& recipe_;
    IndexedBankBinding bank_;
    IndexedPackerSnapshot packet_;
    IndexedOutputObserver output_;
    const uint32_t address_, rows_, bytes_;
};

inline void IndexedDeferredPublication::Publish(std::shared_ptr<IndexedDeferredPacker> owner) noexcept {
    const uint64_t range = (uint64_t(owner->bytes_) << 32) | owner->address_;
    current_ = std::move(owner);
    pending_.store(range, std::memory_order_release);
}

inline bool IndexedDeferredPublication::CanKeepForCall(const IndexedCallAccesses& plan,
    uint32_t site, uint32_t callee, std::span<const uint32_t, 8> entry, uint32_t holder,
    std::span<const mem::PhysicalAllocationOwner> owners) const {
    const mem::BackingLease lease;
    return !current_ || current_->output_.CompareCallAccesses(lease, plan, site, callee, entry,
        holder, owners, true) == PhysicalSpanRelation::Disjoint;
}

inline bool IndexedDeferredPublication::Materialize() {
    if (!pending_.load(std::memory_order_acquire)) return false;
    const mem::BackingLease lease;
    if (!current_) return false;
    const bool stored = current_->Materialize(lease);
    current_.reset();
    pending_.store(0, std::memory_order_release);
    return stored;
}

} // namespace temp_recomp
