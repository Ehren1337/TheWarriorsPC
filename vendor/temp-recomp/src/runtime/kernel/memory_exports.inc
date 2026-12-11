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

// memory

KERNEL_EXPORT(184, NtAllocateVirtualMemory, 5) {
    TEMP_XBE_ZONE("Native guest virtual allocation");
    return temp_recomp::virtual_memory::Allocate(a[0], a[2], a[3], a[4]);
}

KERNEL_EXPORT(199, NtFreeVirtualMemory, 3) {
    TEMP_XBE_ZONE("Native guest virtual release");
    return temp_recomp::virtual_memory::Free(a[0], a[1], a[2]);
}

KERNEL_EXPORT(204, NtProtectVirtualMemory, 4) {
    TEMP_XBE_ZONE("Native guest virtual protection");
    return temp_recomp::virtual_memory::Protect(a[0], a[1], a[2], a[3]);
}

KERNEL_EXPORT(217, NtQueryVirtualMemory, 2) {
    return temp_recomp::virtual_memory::Query(a[0], a[1]);
}

KERNEL_EXPORT(165, MmAllocateContiguousMemory, 1) {
    TEMP_XBE_ZONE("Native guest contiguous allocation");
    return mem::AllocContiguous(a[0], 0, 0xFFFFFFFF, 0);
}

KERNEL_EXPORT(166, MmAllocateContiguousMemoryEx, 5) {
    TEMP_XBE_ZONE("Native guest contiguous allocation");
    return mem::AllocContiguous(a[0], a[1], a[2], a[3]);
}

KERNEL_EXPORT(171, MmFreeContiguousMemory, 1) {
    TEMP_XBE_ZONE("Native guest contiguous release");
    mem::FreeContiguous(a[0]);
    return 0;
}

KERNEL_EXPORT(173, MmGetPhysicalAddress, 1) { return mem::PhysicalFromVirtual(a[0]); }

KERNEL_EXPORT(179, MmQueryAddressProtect, 1) { return mem::QueryAddressProtection(a[0]); }
KERNEL_EXPORT(180, MmQueryAllocationSize, 1) { return mem::AllocationSize(a[0]); }
KERNEL_EXPORT(182, MmSetAddressProtect, 3) {
    const auto status = mem::SetAddressProtection(a[0], a[1], a[2]);
    if (status != kSuccess)
        LOGW("MmSetAddressProtect %08X+%X protection %X failed %08X", a[0], a[1], a[2], status);
    return 0; // The Xbox export is void.
}

KERNEL_EXPORT(167, MmAllocateSystemMemory, 2) { return mem::AllocSystem(a[0], 0x1000); }

KERNEL_EXPORT(172, MmFreeSystemMemory, 2) {
    mem::FreeSystem(a[0]);
    return a[1];
}

KERNEL_EXPORT(169, MmCreateKernelStack, 2) { return mem::AllocStack(a[0]); }

KERNEL_EXPORT(170, MmDeleteKernelStack, 2) {
    mem::FreeStack(a[0]);
    return 0;
}

KERNEL_EXPORT(15, ExAllocatePoolWithTag, 2) { return mem::AllocSystem(a[0]); }

KERNEL_EXPORT(14, ExAllocatePool, 1) { return mem::AllocSystem(a[0]); }

KERNEL_EXPORT(174, MmIsAddressValid, 1) { return mem::IsCommitted(a[0]); }

KERNEL_EXPORT(17, ExFreePool, 1) {
    mem::FreeSystem(a[0]);
    return 0;
}

KERNEL_EXPORT(23, ExQueryPoolBlockSize, 1) { return mem::AllocationSize(a[0]); }

KERNEL_EXPORT(181, MmQueryStatistics, 1) {
    uint32_t o = a[0];
    if (R32(o) != 36) return kInvalidParameter;  // MM_STATISTICS.Length
    mem::Stats s = mem::Query();
    W32(o + 4, s.total_pages);
    W32(o + 8, s.available_pages);
    W32(o + 12, s.virtual_committed * mem::kPage);
    W32(o + 16, s.virtual_committed * mem::kPage);
    W32(o + 20, 0);
    W32(o + 24, s.system_used);
    W32(o + 28, 0);
    W32(o + 32, 0);
    return kSuccess;
}
