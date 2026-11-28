#pragma once

#include "core/host_memory_writes.h"
#include "indexed_geometry_publication.h"
#include "kernel/memory_lease.h"

#include <atomic>
#include <memory>
#include <optional>
#include <span>
#include <utility>

namespace temp_recomp {

// A stable physical capture reuses the allocator's lifetime and existing
// source-write proof. The capture callback stages a bounded CPU read only.
// Commit staged results only if Capture succeeds. Never call guest code or
// submit/wait for GPU work inside its backing lease.
class PhysicalSourceVersion {
public:
    template<class Stage>
    static std::optional<PhysicalSourceVersion> Capture(const mem::BackingLease& lease,
                                                         uint32_t address,uint32_t bytes,Stage&& stage) {
        const auto mapping=lease.PhysicalMappingToken(address,bytes);
        if (!mapping) return {};
        auto owner=lease.RetainPhysicalAllocation(address,bytes);
        const auto identity=owner.LiveIdentity(lease,address,bytes);
        if (!identity) return {};
        const auto offset=mem::PhysicalFromVirtualInline(address);
        const auto canonical=mem::kContiguousBase|offset;
        const auto* source=mapping.base+canonical;
        auto proof=CaptureHostSourceVersion(source,bytes,[] {});
        // Skip the read on hot/busy/unobserved pages. For admitted pages the
        // second check covers writes while the staging callback was running.
        if (!proof) return {};
        std::forward<Stage>(stage)(std::span<const uint8_t>(source,bytes));
        if (mapping!=lease.PhysicalMappingToken(address,bytes) ||
            identity!=owner.LiveIdentity(lease,address,bytes) || !proof->Unchanged(source,bytes)) return {};
        const auto version=NextVersion();
        if (!version) return {};
        return PhysicalSourceVersion{std::move(owner),mapping,std::move(proof),identity,version,offset,bytes};
    }

    PhysicalSourceVersion(PhysicalSourceVersion&&)=default;
    PhysicalSourceVersion& operator=(PhysicalSourceVersion&&)=default;

    // Different virtual aliases of this exact span share the same identity.
    // A released logical allocation remains pinned but cannot admit new work.
    bool Current(const mem::BackingLease& lease,uint32_t address) const noexcept {
        return proof_ && mem::PhysicalFromVirtualInline(address)==offset_ &&
            mapping_==lease.PhysicalMappingToken(address,bytes_) &&
            identity_==owner_.LiveIdentity(lease,address,bytes_) &&
            proof_->Unchanged(mapping_.base+address,bytes_);
    }

    std::optional<IndexedGeometryGeneration> IndexedRows(const mem::BackingLease& lease,
        uint32_t address,uint32_t count,uint32_t stride) const noexcept {
        if (!count || !stride || uint64_t(count)*stride!=bytes_ || !Current(lease,address)) return {};
        return IndexedGeometryGeneration{mapping_.generation,identity_,version_,offset_,count,stride};
    }

    // A ticket identifies the start of one complete command in one observed
    // publication. The command parser owns begin/end and fragment validation.
    std::optional<uint64_t> CommandTicket(const mem::BackingLease& lease,uint32_t address,
                                        uint32_t begin,uint32_t bytes) const noexcept {
        if (!bytes || ((begin|bytes)&3u) || begin>bytes_ || bytes>bytes_-begin || !Current(lease,address)) return {};
        return (uint64_t(version_)<<32)|begin;
    }

private:
    // A bounded version leaves room for the command byte displacement. Never
    // reissue a live or retired ticket when the domain saturates.
    static uint32_t NextVersion() noexcept {
        static std::atomic<uint32_t> current{0};
        auto version=current.load(std::memory_order_relaxed);
        while (version!=UINT32_MAX) {
            if (current.compare_exchange_weak(version,version+1,std::memory_order_relaxed)) return version+1;
        }
        return 0;
    }

    PhysicalSourceVersion(mem::PhysicalAllocationOwner owner,mem::BackingMapToken mapping,
                          std::shared_ptr<const SourceVersionProof> proof,uint64_t identity,
                          uint32_t version,uint32_t offset,uint32_t bytes) noexcept:
        owner_(std::move(owner)),mapping_(mapping),proof_(std::move(proof)),identity_(identity),
        version_(version),offset_(offset),bytes_(bytes) {}

    mem::PhysicalAllocationOwner owner_;
    mem::BackingMapToken mapping_;
    std::shared_ptr<const SourceVersionProof> proof_;
    uint64_t identity_;
    uint32_t version_,offset_,bytes_;
};

} // namespace temp_recomp
