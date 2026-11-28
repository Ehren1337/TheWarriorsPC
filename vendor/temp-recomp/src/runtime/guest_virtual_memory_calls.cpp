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
#include "guest_virtual_memory_calls.h"

#include "core/log.h"
#include "guest_kernel_memory.h"
#include "guest_memory.h"
#include "kernel_status.h"

namespace temp_recomp::virtual_memory {

uint32_t Allocate(uint32_t base_address, uint32_t size_address, uint32_t flags, uint32_t protect) {
    uint32_t base = kernel::R32(base_address);
    uint32_t size = kernel::R32(size_address);
    const uint32_t status = mem::AllocateVirtual(base, size, flags, protect);
    if (status == kernel::kSuccess) {
        kernel::W32(base_address, base);
        kernel::W32(size_address, size);
    } else {
        LOGW("NtAllocateVirtualMemory %08X+%X type %X failed %08X",
             kernel::R32(base_address), kernel::R32(size_address), flags, status);
    }
    return status;
}

uint32_t Free(uint32_t base_address, uint32_t size_address, uint32_t flags) {
    uint32_t base = kernel::R32(base_address);
    uint32_t size = kernel::R32(size_address);
    const uint32_t status = mem::FreeVirtual(base, size, flags);
    if (status == kernel::kSuccess) {
        kernel::W32(base_address, base);
        kernel::W32(size_address, size);
    }
    return status;
}

uint32_t Protect(uint32_t base_address, uint32_t size_address, uint32_t protect, uint32_t previous_address) {
    return mem::ProtectVirtualArguments(base_address, size_address, protect, previous_address);
}

uint32_t Query(uint32_t address, uint32_t result_address) {
    mem::RegionInfo region;
    if (!mem::QueryVirtual(address, region)) return kernel::kInvalidParameter;
    kernel::W32(result_address, region.base);
    kernel::W32(result_address + 4, region.alloc_base);
    kernel::W32(result_address + 8, region.alloc_protect);
    kernel::W32(result_address + 12, region.size);
    kernel::W32(result_address + 16, region.state);
    kernel::W32(result_address + 20, region.protect);
    kernel::W32(result_address + 24, region.type);
    return kernel::kSuccess;
}

} // namespace temp_recomp::virtual_memory
