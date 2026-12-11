/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#include "guest_memory.h"
#include "kernel_status.h"
#include "guest_backing_lease.h"
#include "page_commit_state.h"
#include "reservation_pages.h"
#include "address_ranges.h"
#include "guest_virtual_memory.h"
#include "guest_protection_runs.h"
#include "physical_allocation_lifetime.h"
#include "physical_reclamation.h"
#include "physical_release_history.h"
#include "queued_surface_backing.h"

#include <algorithm>
#include <array>
#include <bit>
#include <memory>
#include <utility>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <vector>

#include "core/log.h"
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
#include "captured_physical_write.h"
#include "guest_write_quiescence.h"
#include "native_host_access.h"
// Destroy the admission services before releasing the gate they refer to.
static std::unique_ptr<temp_recomp::HostWriteExclusion> g_host_access_gate;
static std::unique_ptr<temp_recomp::NativeHostAccess> g_host_access_service;
#endif
#if defined(_WIN32) && defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
#include "physical_write_observation_win.h"
#include <cstdlib>
#include <string>
static std::unique_ptr<temp_recomp::PhysicalWriteObservation>g_physical_observation;
static bool PhysicalFlag(const char*name){const char*v=std::getenv(name);
    if(!v||!std::strcmp(v,"0"))return false;if(!std::strcmp(v,"1"))return true;
    throw std::invalid_argument(std::string(name)+" must be0 or1");}
#endif


#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "guest_backing_win.h"
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace mem {

static uint8_t* g_base = nullptr;
#ifdef _WIN32
static bool g_initial_system_backing = true; // Protected by g_lock.
#endif
static std::recursive_mutex g_lock;
// The private range proof assumes the allocator's original reservation and
// page metadata are from this mapping. Legacy reinitialization retains some
// of that metadata and cannot rejoin the proof domain.
static bool g_managed_private_backing = false;
static temp_recomp::GuestProtectionRuns g_private_page_overrides;
#ifdef _WIN32
static temp_recomp::GuestProtectionRuns g_mapped_page_overrides; // Used without the Windows write observer.
#endif
static constexpr uint32_t kGuestPages = 0x100000;
static constexpr uint32_t kPrivateReadWrite = static_cast<uint32_t>(PrivatePageProtection::ReadWrite);
// Accessed only under g_lock. Saturation permanently disables token reuse.
static uint64_t g_mapping_generation=1;
static uint64_t g_physical_mapping_generation=1;
static temp_recomp::PhysicalReleaseHistory g_physical_releases;
static temp_recomp::PhysicalAllocationLifetimes g_physical_lifetimes;
static void MappingChanged()noexcept{if(g_mapping_generation!=UINT64_MAX)++g_mapping_generation;}
static bool HasPhysicalAllocationOwners()noexcept; // Caller holds g_lock.

static std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime>
ObservePhysicalSource(uint32_t address, const uint8_t* data, size_t bytes) {
    if (bytes > UINT32_MAX) return {};
    const BackingLease lease;
    const auto size = static_cast<uint32_t>(bytes);
    const auto mapping = lease.PhysicalMappingToken(address, size);
    if (!mapping || mapping.base + address != data) return {};
    return lease.ObservePhysicalAllocationLifetime(address, size);
}

static bool AccessPhysicalBacking(const temp_recomp::PhysicalAllocationLifetime& lifetime, uint32_t address,
                                  const uint8_t* data, size_t bytes,
                                  temp_recomp::PhysicalBackingOperation operation, const void* context);

static temp_recomp::QueuedSurfaceCopyOwner RetainSurfaceCopy(temp_recomp::QueuedSurfaceBacking source,
                                                            temp_recomp::QueuedSurfaceBacking destination) {
    const BackingLease lease;
    const auto retain = [&](temp_recomp::QueuedSurfaceBacking backing) {
        if (backing.bytes.empty() || backing.bytes.size() > UINT32_MAX) return PhysicalAllocationOwner{};
        const auto size = static_cast<uint32_t>(backing.bytes.size());
        const auto mapping = lease.PhysicalMappingToken(backing.address, size);
        if (!mapping || mapping.base + backing.address != backing.bytes.data()) return PhysicalAllocationOwner{};
        const auto allocation = lease.ObservePhysicalAllocation(backing.address, size);
        if (!allocation) return PhysicalAllocationOwner{};
        auto owner = lease.RetainPhysicalAllocation(allocation);
        if (!owner) throw std::runtime_error("Could not retain guest backing for a queued surface copy");
        return owner;
    };
    auto source_owner = retain(source);
    auto destination_owner = retain(destination);
    if (!source_owner && !destination_owner) return {};
    return std::make_shared<const std::pair<PhysicalAllocationOwner, PhysicalAllocationOwner>>(
        std::move(source_owner), std::move(destination_owner));
}

uint8_t* Base() { return g_base; }

temp_recomp::HostWriteExclusion* ActiveHostWriteExclusion() noexcept {
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
    return g_host_access_gate.get();
#else
    return nullptr;
#endif
}

// physical memory shows at 0x80000000 and again at 0xF0000000 (write combined view)
static bool InPhysical(uint32_t va) {
    return (va >= kContiguousBase && va < kContiguousBase + kPhysicalSize) ||
           (va >= kWriteCombineBase && va < kWriteCombineBase + kPhysicalSize);
}

#ifdef _WIN32
static bool MappedWriteAllowed(uint32_t address, uint32_t bytes) noexcept;
#endif

bool Init() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if(HasPhysicalAllocationOwners())throw std::logic_error("Retained physical allocations forbid mapping replacement");
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
    if (g_host_access_gate) throw std::logic_error("Enrolled guest backing cannot be reinitialized");
#endif
#if defined(_WIN32) && defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    const bool native_default=!std::getenv("TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION")&&!std::getenv("TEMP_RECOMP_PHYSICAL_WRITE_REUSE");
    const bool observe=native_default||PhysicalFlag("TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION");
    const bool reuse=native_default||PhysicalFlag("TEMP_RECOMP_PHYSICAL_WRITE_REUSE");
    if(reuse&&!observe)throw std::invalid_argument("Physical write reuse requires explicit observation1");
    if(g_physical_observation)throw std::logic_error("Observed physical mapping cannot be initialized again in this process");
#endif
    const uint64_t size = 1ull << 32;
#ifdef _WIN32
    auto* mapped = temp_recomp::MapGuestBackingWindows(size, kContiguousBase, kWriteCombineBase, kPhysicalSize);
#else
    void* p = mmap(reinterpret_cast<void*>(0x100000000ull), size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    uint8_t* mapped = nullptr;
    if (p != MAP_FAILED) {
        auto* reserved = static_cast<uint8_t*>(p);
        int fd = memfd_create("ram", 0);
        if (fd >= 0) {
            if (!ftruncate(fd, kPhysicalSize) &&
                mmap(reserved + kContiguousBase, kPhysicalSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) != MAP_FAILED &&
                mmap(reserved + kWriteCombineBase, kPhysicalSize, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) != MAP_FAILED)
                mapped = reserved;
            close(fd);
        }
        if (!mapped) munmap(reserved, size);
    }
#endif
    if (!mapped) {
        LOGE("memory: could not reserve the 4 GB guest space");
        return false;
    }
#ifdef _WIN32
    // The page bitmap has process lifetime. Legacy reinitialization may
    // replace the backing while leaving old bits, so use real commits there.
    if (g_base) g_initial_system_backing = false;
#endif
    MappingChanged();
    g_physical_releases.Reset();
    g_physical_lifetimes.Reset();
    temp_recomp::PublishPhysicalReclamation();
    if(g_physical_mapping_generation!=UINT64_MAX)++g_physical_mapping_generation;
    g_managed_private_backing = !g_base;
    g_private_page_overrides = {};
#ifdef _WIN32
    g_mapped_page_overrides = {};
#endif
    g_base = mapped;

    [[maybe_unused]] temp_recomp::HostWriteExclusion* capture_access = nullptr;
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
    const size_t half = size_t(size / 2);
    auto access_gate = std::make_unique<temp_recomp::HostWriteExclusion>(
        std::array<temp_recomp::HostWriteExclusion::Range, 2>{{{g_base, half}, {g_base + half, half}}});
    capture_access = access_gate.get();
#endif
#if defined(_WIN32) && defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    // These two section views persist for this process. Normal shutdown/relaunch
    // uses _Exit;the observer shares that lifetime and never outlives its RAM.
    if (observe)
        g_physical_observation = std::make_unique<temp_recomp::PhysicalWriteObservation>(
            g_base + kContiguousBase, g_base + kWriteCombineBase, kPhysicalSize, reuse, capture_access);
#endif
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
#if defined(_WIN32) && defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    if (!observe)
#endif
        g_host_access_service = std::make_unique<temp_recomp::NativeHostAccess>(*access_gate);
    g_host_access_gate = std::move(access_gate);
#endif
    LOGI("memory: guest space at %p", static_cast<void*>(g_base));
    temp_recomp::physical_backing_access.store(&AccessPhysicalBacking, std::memory_order_release);
    temp_recomp::physical_allocation_observer.store(&ObservePhysicalSource, std::memory_order_release);
    temp_recomp::retain_queued_surface_copy.store(&RetainSurfaceCopy, std::memory_order_release);
    return true;
}

// SDK-owned metadata only;actual OS transitions and locking remain here.
// Constant initialization avoids touching a oneMiB byte map during startup.
alignas(4096) static temp_recomp::PageCommitState<kGuestPages> g_committed;

// Stage metadata before a host operation can change the mapping. Decommit
// removes the old overrides so a later allocation starts from fresh rights.
static bool PreparePrivateProtection(uint32_t first, uint32_t end, PrivatePageProtection protection,
                                     std::optional<temp_recomp::GuestProtectionRuns>& next) {
    const auto value = static_cast<uint32_t>(protection);
    if (value == kPrivateReadWrite && g_private_page_overrides.Empty()) return true;
    const auto run = g_private_page_overrides.Query(first, end, kPrivateReadWrite);
    if (run.end == end && run.protection == value) return true;
    try {
        next.emplace(g_private_page_overrides);
        next->Set(first, end, kGuestPages, value, kPrivateReadWrite);
    } catch (const std::bad_alloc&) {
        return false;
    }
    return true;
}

#ifdef _WIN32
static DWORD HostPrivateProtection(PrivatePageProtection protection);

static std::optional<PrivatePageProtection> BasicPrivateProtection(uint32_t protection) {
    switch (protection) {
        case PAGE_NOACCESS: return PrivatePageProtection::NoAccess;
        case PAGE_READONLY: return PrivatePageProtection::ReadOnly;
        case PAGE_READWRITE: return PrivatePageProtection::ReadWrite;
        default: return std::nullopt;
    }
}

// Windows supplies zeroes on first access to newly committed pages. Clear
// only recycled bytes within the allocation, leaving live neighbors intact.
static void ClearRecycledSystemBytes(uint32_t va, uint32_t size, uint32_t first, uint32_t last) {
    if (g_committed.Contains(first, last - first)) {
        std::memset(g_base + va, 0, size);
        return;
    }
    uint32_t page = first;
    while (page < last) {
        if (!g_committed.Test(page)) {
            ++page;
            continue;
        }
        const uint32_t run_start = page++;
        while (page < last && g_committed.Test(page)) ++page;
        const uint32_t start = std::max<uint32_t>(va, run_start * kPage);
        const uint32_t end = std::min<uint32_t>(va + size, page * kPage);
        std::memset(g_base + start, 0, end - start);
    }
}
#endif

template<bool ClearSystemAllocation>
static bool CommitPages(uint32_t va, uint32_t size,
                        PrivatePageProtection protection = PrivatePageProtection::ReadWrite) {
    if (!size || InPhysical(va)) return true;
    uint32_t first = va & ~(kPage - 1);
    uint64_t end = (uint64_t(va) + size + kPage - 1) & ~uint64_t(kPage - 1);
    if (end > (1ull << 32)) return false;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    std::optional<temp_recomp::GuestProtectionRuns> permissions;
    if (!PreparePrivateProtection(first / kPage, static_cast<uint32_t>(end / kPage), protection, permissions))
        return false;
    MappingChanged();
#ifdef _WIN32
    if (!VirtualAlloc(g_base + first, size_t(end - first), MEM_COMMIT, HostPrivateProtection(protection))) {
        LOGE("memory: commit %08X+%X failed", first, uint32_t(end - first));
        return false;
    }
#else
    if (mprotect(g_base + first, size_t(end - first), PROT_READ | PROT_WRITE)) {
        LOGE("memory: commit %08X+%X failed", first, uint32_t(end - first));
        return false;
    }
#endif
    if constexpr (ClearSystemAllocation) {
#ifdef _WIN32
        ClearRecycledSystemBytes(va, size, first / kPage, uint32_t(end / kPage));
#else
        std::memset(g_base + va, 0, size);
#endif
    }
    if(!g_committed.Assign(first>>12,size_t((end-first)>>12),true))
        throw std::logic_error("Committed page metadata range exceeds guest space");
    if (permissions) g_private_page_overrides = std::move(*permissions);
    return true;
}

bool Commit(uint32_t va, uint32_t size) { return CommitPages<false>(va, size); }

static bool DecommitPages(uint32_t va, uint32_t size) {
    if (!size || InPhysical(va)) return true;
    uint32_t first = va & ~(kPage - 1);
    uint64_t end = (uint64_t(va) + size + kPage - 1) & ~uint64_t(kPage - 1);
    if (end > (1ull << 32)) return false;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    std::optional<temp_recomp::GuestProtectionRuns> permissions;
    if (!PreparePrivateProtection(first / kPage, static_cast<uint32_t>(end / kPage),
                                  PrivatePageProtection::ReadWrite, permissions))
        return false;
#ifdef _WIN32
    if (!VirtualFree(g_base + first, size_t(end - first), MEM_DECOMMIT)) {
        LOGE("memory: decommit %08X+%X failed (%lu)", first, uint32_t(end - first), GetLastError());
        return false;
    }
#else
    madvise(g_base + first, size_t(end - first), MADV_DONTNEED);
    mprotect(g_base + first, size_t(end - first), PROT_NONE);
#endif
    MappingChanged();
    if(!g_committed.Assign(first>>12,size_t((end-first)>>12),false))
        throw std::logic_error("Decommitted page metadata range exceeds guest space");
    if (permissions) g_private_page_overrides = std::move(*permissions);
    return true;
}

void Decommit(uint32_t va, uint32_t size) { DecommitPages(va, size); }

bool IsCommitted(uint32_t va) { return InPhysical(va) || g_committed.Test(va>>12); }

BackingLease::BackingLease():lock_(g_lock){}

#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
bool TryPublishCapturedPhysical(const BackingLease& backing,
                                const temp_recomp::HostWriteExclusion::CaptureLease& capture,
                                uint32_t destination, uint32_t bytes,
                                void (*publish)(void*) noexcept, void* context) noexcept {
    auto* gate = ActiveHostWriteExclusion();
    if (!gate || !publish || !backing.ObservePhysicalAllocation(destination, bytes) ||
        backing.PhysicalMappingToken(destination, bytes).base != g_base ||
        !capture.Covers(*gate, g_base + destination, bytes)) return false;
#if defined(_WIN32) && defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    if (g_physical_observation)
        return g_physical_observation->TryPublishCaptured(capture, g_base + destination, bytes, publish, context);
#endif
#ifdef _WIN32
    if (!MappedWriteAllowed(destination, bytes)) return false;
#endif
    publish(context);
    return true;
}

bool TryPublishObservedPhysical(const BackingLease& backing,
                                const temp_recomp::HostWriteExclusion::CaptureLease& capture,
                                std::span<const PhysicalWriteRange> destinations,
                                void (*publish)(void*) noexcept, void* context) noexcept {
#if defined(_WIN32) && defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    auto* gate = ActiveHostWriteExclusion();
    std::array<temp_recomp::MappedWriteEpochs::WriteRange,
               temp_recomp::MappedWriteEpochs::kMaximumWriteRanges> writes;
    if (!gate || !g_physical_observation || !publish || destinations.empty() ||
        destinations.size() > writes.size()) return false;
    uint32_t first = UINT32_MAX, end = 0;
    for (const auto& [start, bytes] : destinations) {
        if (start < kContiguousBase || !bytes ||
            uint64_t(start) + bytes > uint64_t(kContiguousBase) + kPhysicalSize) return false;
        first = std::min(first, start);
        end = std::max(end, start + bytes);
    }
    const auto mapping = backing.PhysicalMappingToken(first, end - first);
    if (!mapping || mapping.base != g_base || !backing.ObservePhysicalAllocation(first, end - first))
        return false;
    for (size_t i = 0; i < destinations.size(); ++i) {
        const auto& [start, bytes] = destinations[i];
        writes[i] = {g_base + start, bytes};
    }
    return g_physical_observation->TryPublishCaptured(
        capture, g_base + first, end - first, std::span(writes.data(), destinations.size()), publish, context);
#else
    return false;
#endif
}
#endif

BackingMapToken BackingLease::MappingToken()const noexcept{
    if(!lock_.owns_lock()||!g_base||g_mapping_generation==UINT64_MAX)return {};
    return {g_base,g_mapping_generation};
}
BackingMapToken BackingLease::PhysicalMappingToken(uint32_t address,uint32_t bytes)const noexcept{
    if(!lock_.owns_lock()||!g_base||!bytes||g_physical_mapping_generation==UINT64_MAX)return {};
    const uint64_t end=uint64_t(address)+bytes;
    const bool physical=(address>=kContiguousBase&&end<=uint64_t(kContiguousBase)+kPhysicalSize)||
        (address>=kWriteCombineBase&&end<=uint64_t(kWriteCombineBase)+kPhysicalSize);
    return physical?BackingMapToken{g_base,g_physical_mapping_generation}:BackingMapToken{};
}
bool BackingLease::Contains(uint32_t address,uint32_t bytes)const {
    if(!lock_.owns_lock()||!g_base||!bytes)return false;
    const uint64_t end=uint64_t(address)+bytes;
    if(end>(1ull<<32))return false;
    const uint32_t first=address>>12,last=uint32_t((end-1)>>12);
    if(first==last)return IsCommitted(address);
    if(last-first==1)return IsCommitted(address)&&IsCommitted((first+1)*kPage);
    // Both physical views are mapped in full by Init and stay mapped until
    // process exit. IsCommitted already accepts every page in these windows.
    if((address>=kContiguousBase&&end<=uint64_t(kContiguousBase)+kPhysicalSize)||
       (address>=kWriteCombineBase&&end<=uint64_t(kWriteCombineBase)+kPhysicalSize))return true;
    if(end<=kContiguousBase||
       (address>=kContiguousBase+kPhysicalSize&&end<=kWriteCombineBase)||
       address>=kWriteCombineBase+kPhysicalSize)
        return g_committed.Contains(first,size_t(last-first)+1);
    for(uint64_t page=address&~uint64_t(kPage-1);page<end;page+=kPage)
        if(!IsCommitted(uint32_t(page)))return false;
    return true;
}


using Ranges = temp_recomp::AddressRanges;

static Ranges g_contig, g_system, g_stacks;
static bool g_ranges_ready = false;
constexpr uint32_t kStackAlignment = 0x10000;

// Allocated only on first successful ownership admission. The fixed table has no
// source bytes,per-copy heap nodes or guest callbacks. Entries cannot be reused
// while a move-only handle still owns their identity.
struct PhysicalOwnerEntry {
    uint64_t identity=0;
    uint32_t base=0,bytes=0,owners=0;
};
struct PhysicalOwnerTable {
    std::array<PhysicalOwnerEntry,PhysicalAllocationOwner::Capacity>entries{};
    uint32_t active=0;

    bool ReleaseRequested(uint32_t slot) const noexcept {
        return (pending_[slot / 64] & (uint64_t(1) << (slot % 64))) != 0;
    }

    void SetReleaseRequested(uint32_t slot, bool requested) noexcept {
        auto& word = pending_[slot / 64];
        const uint64_t mask = uint64_t(1) << (slot % 64);
        word = requested ? word | mask : word & ~mask;
    }

    bool HasPendingRelease(uint32_t base) const noexcept {
        for (size_t word = 0; word < pending_.size(); ++word) {
            for (auto bits = pending_[word]; bits; bits &= bits - 1) {
                const size_t slot = word * 64 + std::countr_zero(bits);
                if (entries[slot].base == base) return true;
            }
        }
        return false;
    }

private:
    // Use the same slots as the owner handles. Normal observation checks only
    // pending releases, while live owners retain their original lifetime.
    std::array<uint64_t, (PhysicalAllocationOwner::Capacity + 63) / 64> pending_{};
};
static std::unique_ptr<PhysicalOwnerTable>g_physical_owners;
static uint64_t g_next_physical_owner_identity=1;
static bool HasPhysicalAllocationOwners()noexcept{return g_physical_owners&&g_physical_owners->active!=0;}
static PhysicalOwnerEntry*PhysicalOwnerAt(uint32_t slot,uint64_t identity)noexcept{
    if(!identity||!g_physical_owners||slot>=g_physical_owners->entries.size())return nullptr;
    auto&entry=g_physical_owners->entries[slot];
    return entry.identity==identity&&entry.owners?&entry:nullptr;
}
PhysicalAllocationOwner BackingLease::RetainPhysicalAllocation(uint32_t address,uint32_t bytes)const{
    if(!Held()||!PhysicalMappingToken(address,bytes))return {};
    const uint32_t canonical=kContiguousBase|PhysicalFromVirtualInline(address);
    uint32_t base=0,extent=0;
    if(!g_contig.Containing(canonical,bytes,base,extent))return {};
    if(g_physical_owners)for(uint32_t slot=0;slot<g_physical_owners->entries.size();++slot){
        auto&entry=g_physical_owners->entries[slot];
        if(entry.identity&&entry.base==base){
            if(g_physical_owners->ReleaseRequested(slot)||entry.bytes!=extent||entry.owners==UINT32_MAX)return {};
            ++entry.owners;return {slot,entry.identity};
        }
    }
    if(g_next_physical_owner_identity==UINT64_MAX)return {};
    if(!g_physical_owners)g_physical_owners=std::make_unique<PhysicalOwnerTable>();
    if(g_physical_owners->active==g_physical_owners->entries.size())return {};
    for(uint32_t slot=0;slot<g_physical_owners->entries.size();++slot){
        auto&entry=g_physical_owners->entries[slot];
        if(!entry.identity){
            const auto identity=g_next_physical_owner_identity++;
            entry={identity,base,extent,1};++g_physical_owners->active;
            return {slot,identity};
        }
    }
    return {};
}
PhysicalAllocationWitness BackingLease::ObservePhysicalAllocation(uint32_t address, uint32_t bytes) const noexcept {
    const auto generation = Held() ? g_physical_releases.Observe() : 0;
    if (!generation || !PhysicalMappingToken(address, bytes)) return {};
    const uint32_t canonical = kContiguousBase | PhysicalFromVirtualInline(address);
    uint32_t base = 0, extent = 0;
    if (!g_contig.Containing(canonical, bytes, base, extent)) return {};
    if (g_physical_owners && g_physical_owners->HasPendingRelease(base)) return {};
    PhysicalAllocationWitness witness;
    witness.generation_ = generation;
    witness.base_ = base;
    witness.bytes_ = extent;
    return witness;
}

bool BackingLease::ConfirmsPhysicalAllocation(PhysicalAllocationWitness witness, uint32_t address,
                                               uint32_t bytes) const noexcept {
    if (!PhysicalMappingToken(address,bytes) || !witness ||
        !g_physical_releases.Current(witness.generation_, witness.base_)) return false;
    const uint32_t canonical = kContiguousBase | PhysicalFromVirtualInline(address);
    return canonical >= witness.base_ && uint64_t(canonical)+bytes <= uint64_t(witness.base_)+witness.bytes_;
}

std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime>
BackingLease::ObservePhysicalAllocationLifetime(uint32_t address, uint32_t bytes) const {
    const auto source = ObservePhysicalAllocation(address, bytes);
    if (!source) return {};
    try {
        return g_physical_lifetimes.Observe(source.base_);
    } catch (const std::bad_alloc&) {
        return {};
    }
}

static bool AccessPhysicalBacking(const temp_recomp::PhysicalAllocationLifetime& lifetime, uint32_t address,
                                  const uint8_t* data, size_t bytes,
                                  temp_recomp::PhysicalBackingOperation operation, const void* context) {
    if (bytes > UINT32_MAX) return false;
    const BackingLease lease;
    const auto size = static_cast<uint32_t>(bytes);
    const auto mapping = lease.PhysicalMappingToken(address, size);
    if (!mapping || mapping.base + address != data || lifetime.Released()) return false;
    const auto canonical = kContiguousBase | PhysicalFromVirtualInline(address);
    uint32_t base = 0, extent = 0;
    return g_contig.Containing(canonical, size, base, extent) &&
           g_physical_lifetimes.Contains(base, lifetime) && operation(context);
}

PhysicalAllocationOwner BackingLease::RetainPhysicalAllocation(PhysicalAllocationWitness witness) const {
    if (!Held() || !witness || !g_physical_releases.Current(witness.generation_, witness.base_)) return {};
    return RetainPhysicalAllocation(witness.base_, witness.bytes_);
}

PhysicalAllocationOwner::~PhysicalAllocationOwner(){Reset();}
PhysicalAllocationOwner::PhysicalAllocationOwner(PhysicalAllocationOwner&&other)noexcept:
    identity_(std::exchange(other.identity_,0)),slot_(other.slot_){}
PhysicalAllocationOwner&PhysicalAllocationOwner::operator=(PhysicalAllocationOwner&&other)noexcept{
    if(this!=&other){Reset();identity_=std::exchange(other.identity_,0);slot_=other.slot_;}
    return *this;
}
void PhysicalAllocationOwner::Reset()noexcept{
    if(!identity_)return;
    std::lock_guard<std::recursive_mutex>lock(g_lock);
    auto*entry=PhysicalOwnerAt(slot_,identity_);
    if(!entry)std::terminate(); // Only an internal lifetime violation can forge a handle.
    identity_=0;
    if(--entry->owners)return;
    if (g_physical_owners->ReleaseRequested(slot_)) {
        if (!g_contig.Free(entry->base)) std::terminate();
        g_physical_lifetimes.Release(entry->base);
        temp_recomp::PublishPhysicalReclamation();
        g_physical_owners->SetReleaseRequested(slot_, false);
    }
    *entry={};--g_physical_owners->active;
}
uint32_t PhysicalAllocationOwner::AllocationBase(const BackingLease&lease)const noexcept{
    if(!lease.Held())return 0;
    const auto*entry=PhysicalOwnerAt(slot_,identity_);return entry?entry->base:0;
}
uint32_t PhysicalAllocationOwner::AllocationBytes(const BackingLease&lease)const noexcept{
    if(!lease.Held())return 0;
    const auto*entry=PhysicalOwnerAt(slot_,identity_);return entry?entry->bytes:0;
}
bool PhysicalAllocationOwner::Contains(const BackingLease&lease,uint32_t address,uint32_t bytes)const noexcept{
    if(!lease.Held()||!lease.PhysicalMappingToken(address,bytes))return false;
    const auto*entry=PhysicalOwnerAt(slot_,identity_);if(!entry)return false;
    const uint32_t canonical=kContiguousBase|PhysicalFromVirtualInline(address);
    return canonical>=entry->base&&uint64_t(canonical)+bytes<=uint64_t(entry->base)+entry->bytes;
}
uint64_t PhysicalAllocationOwner::LiveIdentity(const BackingLease& lease,uint32_t address,uint32_t bytes)const noexcept{
    if(!Contains(lease,address,bytes))return 0;
    const auto*entry=PhysicalOwnerAt(slot_,identity_);
    return entry&&!g_physical_owners->ReleaseRequested(slot_)?entry->identity:0;
}


using GuestVirtualMemory = temp_recomp::GuestVirtualMemory;
static_assert(kPage == GuestVirtualMemory::kPage && kMemCommit == GuestVirtualMemory::kCommit &&
              kMemReserve == GuestVirtualMemory::kReserve && kMemRelease == GuestVirtualMemory::kRelease &&
              kMemTopDown == GuestVirtualMemory::kTopDown);
static GuestVirtualMemory g_virtual(kUserLow, kUserHigh);

static bool IsManagedPrivateRange(uint32_t address, uint32_t bytes) {
    if (!g_managed_private_backing || !bytes) return false;
    if (address >= kUserLow && uint64_t(address) + bytes <= kUserHigh)
        return g_virtual.ContainsImage(address, bytes);
    if (address < kStackBase || uint64_t(address) + bytes > uint64_t(kStackBase) + kStackSize)
        return false;
    uint32_t base = 0, size = 0;
    return g_stacks.Containing(address, bytes, base, size) && address - base >= kStackAlignment;
}

static bool PrivateAccessAllowed(uint32_t address, uint32_t bytes, bool write) {
    if (g_private_page_overrides.Empty()) return true;
    const auto end = static_cast<uint32_t>((uint64_t(address) + bytes - 1) / kPage + 1);
    for (auto first = address / kPage; first < end;) {
        const auto run = g_private_page_overrides.Query(first, end, kPrivateReadWrite);
        if (run.protection != kPrivateReadWrite &&
            (write || run.protection != static_cast<uint32_t>(PrivatePageProtection::ReadOnly)))
            return false;
        first = run.end;
    }
    return true;
}

bool BackingLease::PrivatePagesHaveDefaultProtection() const noexcept {
    return Held() && g_base && g_private_page_overrides.Empty();
}

bool BackingLease::AllowsCommittedPrivate(uint32_t address, uint32_t bytes, bool write) const {
    static_assert(kUserHigh <= kContiguousBase);
    static_assert(kStackBase >= kContiguousBase + kPhysicalSize &&
                  uint64_t(kStackBase) + kStackSize <= kWriteCombineBase);
    if (!Held() || !g_base || !bytes) return false;

    const uint64_t end = uint64_t(address) + bytes;
    const bool user = address >= kUserLow && end <= kUserHigh;
    const bool stack = address >= kStackBase && end <= uint64_t(kStackBase) + kStackSize;
    if (!user && !stack) return false;

    // Private ranges cannot contain either physical alias. Check only their
    // committed pages under the same lease as the permission query.
    const size_t first = address / kPage;
    const size_t last = (end - 1) / kPage;
    const bool committed = first == last ? g_committed.Test(first) :
        g_committed.Contains(first, last - first + 1);
    return committed && PrivateAccessAllowed(address, bytes, write);
}

bool BackingLease::AllowsStackConversion(const uint8_t* base, uint32_t frame, uint32_t sp, uint32_t arguments) const {
    if (!Held() || !base || g_base != base || g_mapping_generation == UINT64_MAX || frame >= sp) return false;
    const uint64_t end = uint64_t(sp) + arguments;
    if (end > (uint64_t{1} << 32) || end - frame > UINT32_MAX) return false;
    const auto bytes = uint32_t(end - frame);
    if (g_private_page_overrides.Empty()) return Contains(frame, bytes);
    // The scratch already requires write access on this page. When the
    // arguments cross a page boundary, preserve their weaker read requirement.
    if (arguments && frame / kPage == (end - 1) / kPage)
        return AllowsCommittedPrivate(frame, bytes, true);
    return AllowsCommittedPrivate(frame, sp - frame, true) &&
        (!arguments || AllowsCommittedPrivate(sp, arguments, false));
}

bool BackingLease::AllowsManagedPrivate(uint32_t address, uint32_t bytes, bool write) const {
    return Held() && IsManagedPrivateRange(address, bytes) && Contains(address, bytes) &&
           PrivateAccessAllowed(address, bytes, write);
}

#ifdef _WIN32
static DWORD HostPrivateProtection(PrivatePageProtection protection) {
    switch (protection) {
        case PrivatePageProtection::NoAccess: return PAGE_NOACCESS;
        case PrivatePageProtection::ReadOnly: return PAGE_READONLY;
        case PrivatePageProtection::ReadWrite: return PAGE_READWRITE;
        case PrivatePageProtection::Guarded: return PAGE_READWRITE | PAGE_GUARD;
    }
    return 0;
}

static DWORD MappedProtection(uint32_t address) noexcept {
#if defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    if (g_physical_observation) return g_physical_observation->GuestProtection(g_base + address);
#endif
    const auto first = address / kPage;
    return g_mapped_page_overrides.Query(first, first + 1, PAGE_READWRITE).protection;
}

static bool MappedWriteAllowed(uint32_t address, uint32_t bytes) noexcept {
#if defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    if (g_physical_observation) {
        if (!g_physical_observation->HasGuestProtection()) return true;
        const auto end = uint64_t(address) + bytes;
        for (uint64_t page = address & ~(kPage - 1); page < end; page += kPage)
            if (InPhysical(uint32_t(page)) && MappedProtection(uint32_t(page)) != PAGE_READWRITE) return false;
        return true;
    }
#endif
    if (g_mapped_page_overrides.Empty()) return true;
    const auto first = address / kPage;
    const auto end = uint32_t((uint64_t(address) + bytes + kPage - 1) / kPage);
    const auto run = g_mapped_page_overrides.Query(first, end, PAGE_READWRITE);
    return run.protection == PAGE_READWRITE && run.end == end;
}

// The caller holds g_lock and has checked the range is inside one alias.
static uint32_t ApplyMappedProtection(uint32_t address, uint32_t bytes, DWORD protection, bool unpublished = false) {
#if defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    if (g_physical_observation) {
        using Change = temp_recomp::MappedWriteEpochs::GuestChange;
        auto result = g_physical_observation->SetGuestProtection(g_base + address, bytes, protection, unpublished);
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
        if (result == Change::NeedsGuestExclusion) {
            auto guest = temp_recomp::NativeGuestExecutionDomain().TryCapture();
            if (guest) result = g_physical_observation->SetGuestProtection(g_base + address, bytes, protection, true);
        }
#endif
        return result == Change::Applied ? kernel::kSuccess : kernel::kUnsuccessful;
    }
#else
    (void)unpublished;
#endif
    const auto first = address / kPage, end = first + bytes / kPage;
    const auto run = g_mapped_page_overrides.Query(first, end, PAGE_READWRITE);
    if (run.protection == protection && run.end == end) return kernel::kSuccess;
    try {
        auto next = g_mapped_page_overrides;
        next.Set(first, end, kGuestPages, protection, PAGE_READWRITE);
        DWORD previous = 0;
        if (!VirtualProtect(g_base + address, bytes, protection, &previous)) return kernel::kUnsuccessful;
        g_mapped_page_overrides = std::move(next);
        return kernel::kSuccess;
    } catch (const std::bad_alloc&) {
        return kernel::kNoMemory;
    }
}

static bool RestoreMappedAllocation(uint32_t address, uint32_t bytes) {
    bool restricted = !g_mapped_page_overrides.Empty();
#if defined(TEMP_RECOMP_PHYSICAL_WRITE_OBSERVATION)
    if (g_physical_observation) restricted = g_physical_observation->HasGuestProtection();
#endif
    if (!restricted) return true;
    // The allocator has reserved this range and no earlier owner can retain
    // it. Clear per-view permissions before zeroing and returning the address.
    const auto alias = kWriteCombineBase | PhysicalFromVirtualInline(address);
    return ApplyMappedProtection(address, bytes, PAGE_READWRITE, true) == kernel::kSuccess &&
           ApplyMappedProtection(alias, bytes, PAGE_READWRITE, true) == kernel::kSuccess;
}

static bool ApplyPrivateProtection(uint32_t address, uint32_t bytes,
                                   PrivatePageProtection protection, DWORD& previous) {
    const auto host_protect = HostPrivateProtection(protection);
    if (!host_protect) return false;
    const auto first = address / kPage, end = first + bytes / kPage;
    // Prepare restricted-page nodes before changing the host mapping. Commit,
    // check and release share this lock, so the ledger and host change together.
    std::optional<temp_recomp::GuestProtectionRuns> staged;
    if (!PreparePrivateProtection(first, end, protection, staged)) return false;
    if (!VirtualProtect(g_base + address, bytes, host_protect, &previous)) return false;
    if (staged) g_private_page_overrides = std::move(*staged);
    MappingChanged();
    return true;
}
#endif

bool BackingLease::AllowsPhysicalWrite(uint32_t address, uint32_t bytes) const noexcept {
    if (!PhysicalMappingToken(address, bytes)) return false;
#ifdef _WIN32
    return MappedWriteAllowed(address, bytes);
#else
    return true;
#endif
}

bool ProtectManagedPrivate(uint32_t address, uint32_t bytes, PrivatePageProtection protection) {
#ifdef _WIN32
    if (address % kPage || bytes % kPage) return false;
    const BackingLease backing;
    if (!IsManagedPrivateRange(address, bytes) || !backing.Contains(address, bytes)) return false;
    DWORD previous;
    return ApplyPrivateProtection(address, bytes, protection, previous);
#else
    (void)address;
    (void)bytes;
    (void)protection;
    return false;
#endif
}

static void EnsureRanges() {
    if (g_ranges_ready) return;
    g_ranges_ready = true;
    g_contig.Init(kContiguousBase + kKernelDataSize, kPhysicalSize - kKernelDataSize);
    g_system.Init(kSystemBase, kSystemSize);
    g_stacks.Init(kStackBase, kStackSize);
    g_virtual.Init();
    Commit(kKernelDataBase, kKernelDataSize);
}

bool ReserveImage(uint32_t base, uint32_t size) {
    if (!temp_recomp::PlanGuestImageReservation(base, size, kUserLow, kUserHigh)) return false;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    return g_virtual.ReserveImage(base, size, Commit, DecommitPages);
}

uint32_t AllocateVirtual(uint32_t& base, uint32_t& size, uint32_t type, uint32_t protect) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
#ifdef _WIN32
    if (g_managed_private_backing && protect != PAGE_READWRITE)
        if (const auto policy = BasicPrivateProtection(protect))
            return g_virtual.Allocate(base, size, type, protect, [policy](uint32_t first, uint32_t bytes) {
                return CommitPages<false>(first, bytes, *policy);
            });
#endif
    return g_virtual.Allocate(base, size, type, protect, Commit);
}

uint32_t FreeVirtual(uint32_t& base, uint32_t& size, uint32_t type) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    return g_virtual.Free(base, size, type, DecommitPages);
}

#ifdef _WIN32
static uint32_t ProtectVirtual(uint32_t& base, uint32_t& size, PrivatePageProtection policy,
                              uint32_t& previous, bool include_image_and_stack = false) {
    if (!size) return kernel::kInvalidParameter;
    const uint32_t first = base & ~(kPage - 1);
    const uint64_t end = (uint64_t(base) + size + kPage - 1) & ~uint64_t(kPage - 1);
    if (end > UINT32_MAX || !g_managed_private_backing) return kernel::kConflictingAddresses;
    const auto bytes = static_cast<uint32_t>(end - first);
    const bool private_user = first >= kUserLow && end <= kUserHigh && g_virtual.ContainsReservation(first, bytes);
    if (!private_user && !(include_image_and_stack && IsManagedPrivateRange(first, bytes)))
        return kernel::kConflictingAddresses;
    if (!g_committed.Contains(first / kPage, bytes / kPage)) return kernel::kNotCommitted;
    DWORD prior;
    if (!ApplyPrivateProtection(first, bytes, policy, prior)) return kernel::kUnsuccessful;
    base = first;
    size = bytes;
    previous = prior;
    return kernel::kSuccess;
}
#endif

uint32_t ProtectVirtualArguments(uint32_t base_slot, uint32_t size_slot,
                                 uint32_t protection, uint32_t previous_slot) {
#ifdef _WIN32
    const auto policy = BasicPrivateProtection(protection);
    if (!policy) return kernel::kInvalidPageProtection;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    const uint32_t outputs[]{base_slot, size_slot, previous_slot};
    {
        const BackingLease backing;
        for (const auto slot : outputs)
            if (!slot || !backing.Contains(slot, sizeof(uint32_t)) ||
                !PrivateAccessAllowed(slot, sizeof(uint32_t), true) ||
                !MappedWriteAllowed(slot, sizeof(uint32_t))) return kernel::kAccessViolation;
    }

    uint32_t base, size, previous;
    std::memcpy(&base, g_base + base_slot, sizeof(base));
    std::memcpy(&size, g_base + size_slot, sizeof(size));
    if (size && *policy != PrivatePageProtection::ReadWrite) {
        const auto first = base & ~(kPage - 1);
        const auto end = (uint64_t(base) + size + kPage - 1) & ~uint64_t(kPage - 1);
        for (const auto slot : outputs)
            if (slot < end && uint64_t(slot) + sizeof(uint32_t) > first)
                return kernel::kAccessViolation;
    }

    const auto status = ProtectVirtual(base, size, *policy, previous);
    if (status != kernel::kSuccess) return status;
    std::memcpy(g_base + base_slot, &base, sizeof(base));
    std::memcpy(g_base + size_slot, &size, sizeof(size));
    std::memcpy(g_base + previous_slot, &previous, sizeof(previous));
    return status;
#else
    (void)base_slot;
    (void)size_slot;
    (void)protection;
    (void)previous_slot;
    return kernel::kNotSupported;
#endif
}

bool QueryVirtual(uint32_t addr, RegionInfo& out) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    temp_recomp::GuestVirtualRegion region;
    const bool found = g_virtual.Query(addr, region);
#ifdef _WIN32
    if (found && g_managed_private_backing && region.state == kMemCommit) {
        const auto first = region.base / kPage;
        const auto run = g_private_page_overrides.Query(first, first + region.size / kPage, kPrivateReadWrite);
        region.size = (run.end - first) * kPage;
        region.protect = HostPrivateProtection(static_cast<PrivatePageProtection>(run.protection));
    }
#endif
    out = {region.base, region.alloc_base, region.alloc_protect, region.size,
           region.state, region.protect, region.type};
    return found;
}

uint32_t QueryAddressProtection(uint32_t address) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (!g_base || !IsCommitted(address)) return 0;
#ifdef _WIN32
    if (InPhysical(address)) return MappedProtection(address);
    const auto page = address / kPage;
    const auto run = g_private_page_overrides.Query(page, page + 1, kPrivateReadWrite);
    return HostPrivateProtection(static_cast<PrivatePageProtection>(run.protection));
#else
    return 4; // PAGE_READWRITE
#endif
}

uint32_t SetAddressProtection(uint32_t address, uint32_t bytes, uint32_t protection) {
#ifdef _WIN32
    const auto policy = BasicPrivateProtection(protection);
    if (!policy) return kernel::kInvalidPageProtection;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (InPhysical(address)) {
        if (protection != PAGE_READONLY && protection != PAGE_READWRITE) return kernel::kNotSupported;
        if (!bytes) return kernel::kInvalidParameter;
        const auto first = address & ~(kPage - 1);
        const auto end = (uint64_t(address) + bytes + kPage - 1) & ~uint64_t(kPage - 1);
        if (end > UINT32_MAX) return kernel::kConflictingAddresses;
        const auto extent = uint32_t(end - first);
        if (!BackingLease().ObservePhysicalAllocation(first, extent)) return kernel::kConflictingAddresses;
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
        auto host = g_host_access_gate->TryCapture();
        if (!host) return kernel::kUnsuccessful;
#endif
        return ApplyMappedProtection(first, extent, protection);
    }
    uint32_t previous;
    return ProtectVirtual(address, bytes, *policy, previous, true);
#else
    (void)address;
    (void)bytes;
    (void)protection;
    return kernel::kNotSupported;
#endif
}

uint32_t AllocContiguous(uint32_t size, uint32_t lowest, uint32_t highest, uint32_t align) {
    // Validate before rounding so an oversized request cannot wrap to one page.
    if (size > kPhysicalSize - kKernelDataSize) return 0;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    size = (size + kPage - 1) & ~(kPage - 1);
    if (!size) size = kPage;
    align = std::max<uint32_t>(align, kPage);
    uint32_t lo = kContiguousBase | (lowest & (kPhysicalSize - 1));
    uint32_t hi = highest >= kPhysicalSize - 1 ? kContiguousBase + kPhysicalSize - 1 : kContiguousBase | highest;
    // Unrestricted requests must not consume low-address storage first:
    // hardware-visible reports and other bounded allocations still need it.
    // No pages are reserved; explicit upper bounds retain their original range.
    const bool unrestricted = hi == kContiguousBase + kPhysicalSize - 1;
    uint32_t a = g_contig.Alloc(size, align, lo, hi, unrestricted);
    if (!a) {
        // A refused request is normal API behavior, not a runtime fault: some
        // titles probe the largest available block by retrying smaller sizes.
        // Report it (kept in diagnostic logs) instead of logging an error.
        LOGR("memory: contiguous allocation of %X bytes failed (%X..%X align %X), %llu KB in use", size, lowest, highest, align,
             (unsigned long long)(g_contig.Used() >> 10));
        return 0;
    }
#ifdef _WIN32
    if (!RestoreMappedAllocation(a, size)) {
        if (!g_contig.Free(a)) std::terminate();
        return 0;
    }
#endif
    Commit(a, size);
    std::memset(g_base + a, 0, size);
    return a;
}

void FreeContiguous(uint32_t va) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if(HasPhysicalAllocationOwners())for(uint32_t slot=0;slot<g_physical_owners->entries.size();++slot){
        const auto& entry = g_physical_owners->entries[slot];
        if(entry.identity&&entry.base==va){
            if (!g_physical_owners->ReleaseRequested(slot)) {
                g_physical_releases.Release(va);
                g_physical_lifetimes.ReleasePending(va);
                g_physical_owners->SetReleaseRequested(slot, true);
            }
            return;
        }
    }
    uint32_t size;
    if (g_contig.Free(va, &size)) {
        g_physical_releases.Release(va);
        g_physical_lifetimes.Release(va);
        Decommit(va, size);
        temp_recomp::PublishPhysicalReclamation();
    }
}

uint32_t AllocSystem(uint32_t size, uint32_t align) {
    if (size > kSystemSize) return 0;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    size = (size + 15) & ~15u;
    if (!size) size = 16;
    uint32_t a = g_system.Alloc(size, std::max<uint32_t>(align, 16), kSystemBase, kSystemBase + kSystemSize - 1, false);
    if (!a) return 0;
#ifdef _WIN32
    // System pool backing is private, and this allocator commits it read/write.
    // Under the memory lock a committed range can be reused without a host call.
    const uint32_t first_page = a / kPage;
    const uint32_t last_page = (a + size - 1) / kPage;
    if (g_base && g_initial_system_backing &&
        g_committed.Contains(first_page, last_page - first_page + 1)) {
        MappingChanged();
        std::memset(g_base + a, 0, size);
        return a;
    }
#endif
    if (!CommitPages<true>(a, size)) {
        g_system.Free(a);
        return 0;
    }
    return a;
}

void FreeSystem(uint32_t va) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    g_system.Free(va);
}

uint32_t AllocStack(uint32_t size) {
    const uint64_t committed = (uint64_t(size) + kStackAlignment - 1) & ~uint64_t(kStackAlignment - 1);
    // Reserve a guard range below the stack.
    const uint64_t reserved = committed + kStackAlignment;
    if (reserved > kStackSize) return 0;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    EnsureRanges();
    const auto base = g_stacks.Alloc(uint32_t(reserved), kStackAlignment, kStackBase,
                                    kStackBase + kStackSize - 1, false);
    if (!base) return 0;
    if (!Commit(base + kStackAlignment, uint32_t(committed))) {
        g_stacks.Free(base);
        return 0;
    }
    return base + uint32_t(reserved);
}

void FreeStack(uint32_t top) {
    if (!top) return;
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    uint32_t base, size;
    if (!g_stacks.Containing(top - 1, 1, base, size) || top != base + size) return;
    // Keep the range owned until the host really releases its committed pages.
    if (DecommitPages(base, size)) g_stacks.Free(base);
}

uint32_t AllocationSize(uint32_t va) {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    if (uint32_t s = g_contig.SizeOf(va)) return s;
    if (uint32_t s = g_system.SizeOf(va)) return s;
    return g_virtual.AllocationSize(va);
}

uint32_t PhysicalFromVirtual(uint32_t va) {
    if (InPhysical(va)) return va & (kPhysicalSize - 1);
    return va;
}

uint32_t VirtualFromPhysical(uint32_t pa) {
    if (pa < kPhysicalSize) return kContiguousBase | pa;
    return pa;
}

Stats Query() {
    std::lock_guard<std::recursive_mutex> lock(g_lock);
    Stats s{};
    s.total_pages = kPhysicalSize / kPage;
    const uint32_t vc = g_virtual.CommittedPages();
    s.virtual_committed = vc;
    s.contiguous_used = uint32_t(g_contig.Used() / kPage);
    s.system_used = uint32_t(g_system.Used() / kPage);
    uint64_t used = vc + s.contiguous_used + s.system_used;
    s.available_pages = used >= s.total_pages ? 0 : uint32_t(s.total_pages - used);
    return s;
}

}  // namespace mem
