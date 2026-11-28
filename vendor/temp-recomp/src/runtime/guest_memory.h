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
#pragma once
#include "guest_memory_layout.h"

namespace mem {

// NT allocation flags
constexpr uint32_t kMemCommit = 0x1000, kMemReserve = 0x2000, kMemDecommit = 0x4000, kMemRelease = 0x8000,
                   kMemTopDown = 0x100000, kMemNoZero = 0x800000;

bool Init();
bool Commit(uint32_t va, uint32_t size);
void Decommit(uint32_t va, uint32_t size);

enum class PrivatePageProtection { NoAccess, ReadOnly, ReadWrite, Guarded };
// Host-side protection for page-aligned, committed SDK image and stack pages.
// These private mappings are owned by this allocator. Route host protection
// changes through here so backing leases see the same rights as the host.
bool ProtectManagedPrivate(uint32_t address, uint32_t bytes, PrivatePageProtection protection);

// user virtual space, NTSTATUS results
uint32_t AllocateVirtual(uint32_t& base, uint32_t& size, uint32_t type, uint32_t protect);
uint32_t FreeVirtual(uint32_t& base, uint32_t& size, uint32_t type);
uint32_t ProtectVirtualArguments(uint32_t base_slot, uint32_t size_slot,
                                 uint32_t protection, uint32_t previous_slot);
struct RegionInfo {
    uint32_t base, alloc_base, alloc_protect, size, state, protect, type;
};
bool QueryVirtual(uint32_t addr, RegionInfo& out);
uint32_t QueryAddressProtection(uint32_t address);
uint32_t SetAddressProtection(uint32_t address, uint32_t bytes, uint32_t protection);
bool ReserveImage(uint32_t base, uint32_t size);

uint32_t AllocContiguous(uint32_t size, uint32_t lowest, uint32_t highest, uint32_t align);
void FreeContiguous(uint32_t va);
uint32_t AllocationSize(uint32_t va);  // any allocator, 0 if unknown

uint32_t AllocSystem(uint32_t size, uint32_t align = 16);  // Returns zeroed storage on success.
void FreeSystem(uint32_t va);

uint32_t AllocStack(uint32_t size);  // returns the top, guard below the bottom
void FreeStack(uint32_t top);

// Inline form for hot admission. Keep equality with the existing external
// function: address-alias tests compare both, including an exhaustive option.
constexpr uint32_t PhysicalFromVirtualInline(uint32_t va) noexcept {
    const bool physical=(va>=kContiguousBase&&va<kContiguousBase+kPhysicalSize)||
        (va>=kWriteCombineBase&&va<kWriteCombineBase+kPhysicalSize);
    return physical?va&(kPhysicalSize-1):va;
}
uint32_t PhysicalFromVirtual(uint32_t va);
uint32_t VirtualFromPhysical(uint32_t pa);

struct Stats {
    uint32_t total_pages, available_pages, virtual_committed, contiguous_used, system_used;
};
Stats Query();

}  // namespace mem
