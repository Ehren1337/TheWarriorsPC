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
// Borrowed backing stability while executing an already-proven pure region.
#pragma once
#include <cstdint>
#include <memory>
#include <mutex>
namespace temp_recomp { class HostWriteExclusion; class PhysicalAllocationLifetime; }
namespace mem {
// Published during Init before guest or native workers start.
temp_recomp::HostWriteExclusion* ActiveHostWriteExclusion() noexcept;
// Mapping identity only,never retained ownership. Compare with a fresh token
// while a current lease is held. An invalid token forbids proof reuse.
struct BackingMapToken {
    const uint8_t*base=nullptr;uint64_t generation=0;
    explicit operator bool()const noexcept{return base&&generation;}
    friend bool operator==(const BackingMapToken&,const BackingMapToken&)=default;
};
// Serializes other-thread allocation/free/commit/decommit with existing runtime
// allocator lock. This lease owns no allocations or snapshots; explicit
// RetainPhysicalAllocation handles have a separate lifetime. Caller must not
// mutate mappings from the same thread,wait for guest work or run opaque calls
// while holding it. Release before draining older graphics;reacquire/revalidate
// afterward. Graphics lock precedes this lock when both are needed.

class BackingLease;
// A momentary observation of live physical allocation state. It never
// retains storage across an unproved guest call.
class PhysicalAllocationWitness {
    friend class BackingLease;
    uint64_t generation_ = 0;
    uint32_t base_ = 0, bytes_ = 0;
public:
    explicit operator bool() const noexcept { return generation_ != 0; }
    friend bool operator==(const PhysicalAllocationWitness&,const PhysicalAllocationWitness&) = default;
};
// Owns one actual contiguous allocation,not merely its physical mapping.
// Move-only handles bound metadata and keep FreeContiguous from recycling the
// allocation until its final owner is released. Contents remain mutable: callers
// must still prove/validate their own source data and publication order.
class PhysicalAllocationOwner {
    friend class BackingLease;
    uint64_t identity_=0;
    uint32_t slot_=0;
    PhysicalAllocationOwner(uint32_t slot,uint64_t identity):identity_(identity),slot_(slot){}
public:
    static constexpr uint32_t Capacity=256;
    PhysicalAllocationOwner()=default;
    ~PhysicalAllocationOwner();
    PhysicalAllocationOwner(const PhysicalAllocationOwner&)=delete;
    PhysicalAllocationOwner&operator=(const PhysicalAllocationOwner&)=delete;
    PhysicalAllocationOwner(PhysicalAllocationOwner&&)noexcept;
    PhysicalAllocationOwner&operator=(PhysicalAllocationOwner&&)noexcept;
    explicit operator bool()const noexcept{return identity_!=0;}
    void Reset()noexcept;
    uint32_t AllocationBase(const BackingLease&)const noexcept;
    uint32_t AllocationBytes(const BackingLease&)const noexcept;
    bool Contains(const BackingLease&,uint32_t address,uint32_t bytes)const noexcept;
    // Public identity is valid only for a live owned span under the lease.
    uint64_t LiveIdentity(const BackingLease&,uint32_t address,uint32_t bytes)const noexcept;
};

class BackingLease {
    std::unique_lock<std::recursive_mutex>lock_;
    uint64_t revision_=1;
    void AdvanceRevision()noexcept{if(revision_!=UINT64_MAX)++revision_;}
public:
    BackingLease();
    BackingLease(const BackingLease&)=delete;
    BackingLease&operator=(const BackingLease&)=delete;
    bool Contains(uint32_t address,uint32_t bytes)const;
    // Existing commitment and ownership proofs still apply. The result is
    // valid only during this lease's current held interval.
    bool PrivatePagesHaveDefaultProtection() const noexcept;
    // Access to committed pages with private backing, including ordinary heap
    // reservations. Physical callers must verify ownership separately.
    bool AllowsCommittedPrivate(uint32_t address, uint32_t bytes, bool write) const;
    // Validate a managed conversion's writable scratch and adjacent read-only
    // arguments under the same backing lease as the conversion itself.
    bool AllowsStackConversion(const uint8_t* base, uint32_t frame, uint32_t sp, uint32_t arguments) const;
    // Current CPU permissions after the caller has proved the physical allocation.
    bool AllowsPhysicalWrite(uint32_t address, uint32_t bytes) const noexcept;
    // Live access to an SDK-owned XBE reservation or committed stack allocation.
    // Holds only while this lease stays locked and no same-thread mutation runs.
    bool AllowsManagedPrivate(uint32_t address, uint32_t bytes, bool write) const;
    // Only wholly contained live contiguous allocations can be retained. Both
    // permanent physical aliases refer to the same owner. Unsupported/full or
    // already-freed allocations return an empty handle without changing state.
    PhysicalAllocationOwner RetainPhysicalAllocation(uint32_t address,uint32_t bytes)const;
    PhysicalAllocationWitness ObservePhysicalAllocation(uint32_t address, uint32_t bytes) const noexcept;
    // Identifies a live allocation of the entire span without retaining pages.
    std::shared_ptr<const temp_recomp::PhysicalAllocationLifetime>
    ObservePhysicalAllocationLifetime(uint32_t address, uint32_t bytes) const;
    // Check the span and recent releases while the allocator lease is held.
    // A witness outside the retained release history requires a fresh observation.
    // Both physical aliases qualify, without taking ownership of any pages.
    bool ConfirmsPhysicalAllocation(PhysicalAllocationWitness, uint32_t address, uint32_t bytes) const noexcept;
    PhysicalAllocationOwner RetainPhysicalAllocation(PhysicalAllocationWitness witness) const;
    // Global managed-mapping generation,unlike StableRevision below. Init and
    // virtual commit/decommit attempts invalidate it under the allocator mutex.
    // Unheld,uninitialized or saturated state returns an invalid token. It does
    // not track guest data,allocation ownership,code identity or caller roots.
    BackingMapToken MappingToken()const noexcept;
    // Identity of a range wholly inside one permanent physical RAM alias.
    // Unrelated virtual commits do not replace that mapping. Init, unheld,
    // invalid ranges and saturation invalidate this separate token domain.
    // Like MappingToken, this does not promise allocation or content ownership.
    BackingMapToken PhysicalMappingToken(uint32_t address,uint32_t bytes)const noexcept;
    bool Held()const noexcept{return lock_.owns_lock();}
    // Identifies one uninterrupted held interval. Saturation disables reuse;
    // the token can never wrap and accidentally match an earlier interval.
    uint64_t StableRevision()const noexcept{return Held()&&revision_!=UINT64_MAX?revision_:0;}
    void Unlock(){lock_.unlock();AdvanceRevision();}
    void Lock(){lock_.lock();AdvanceRevision();}
};
} // namespace mem
