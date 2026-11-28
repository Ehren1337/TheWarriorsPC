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

#include "../render/d3d12_guest_memory.h"
#include "../runtime/guest_kernel_memory.h"
#include "../runtime/guest_memory.h"

namespace temp_recomp {

inline D3D12GuestMemory XboxD3D12GuestMemory() noexcept {
    return {
        &kernel::g_base,
        mem::VirtualFromPhysical,
        [](uint32_t address) -> D3D12PhysicalAddress {
            const auto offset = mem::PhysicalFromVirtualInline(address);
            if (offset == address || offset >= mem::kPhysicalSize) return {};
            return {mem::kContiguousBase | offset, offset >= mem::kKernelDataSize};
        },
        mem::AllocationSize,
    };
}

} // namespace temp_recomp

