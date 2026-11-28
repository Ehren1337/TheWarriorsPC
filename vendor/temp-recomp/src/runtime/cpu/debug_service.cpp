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
// Moved from the project's bundled XboxXBERecomp runtime/cpu/debug_service.cpp.
#include "debug_service.h"
#include "x86_ops.h"
#include "../core/log.h"
#include "../guest_backing_lease.h"
#include "../guest_kernel_memory.h"

void x86_debug_service(X86Context& ctx, uint32_t va) {
    std::string text;
    try {
        mem::BackingLease lease;
        struct Memory {
            const mem::BackingLease& lease;
            bool Contains(uint32_t p,uint32_t n)const{return lease.Contains(p,n);}
            uint16_t Read16(uint32_t p)const{return kernel::R16(p);}
            uint32_t Read32(uint32_t p)const{return kernel::R32(p);}
            std::string Copy(uint32_t p,uint32_t n)const{return {static_cast<const char*>(kernel::HostPtr(p)),n};}
        } memory{lease};
        text = x86_debug::PrintMessage(ctx.eax, ctx.ecx, memory);
    } catch (const std::invalid_argument& error) {
        x86_trap(ctx, va, error.what());
    }
    // Log only after releasing the memory lease. Embedded NULs retain a visible
    // representation instead of truncating the rest of a counted message.
    LOGI("Xbox debug (%zu bytes): %s", text.size(), x86_debug::LogText(text).c_str());
    ctx.eax = 0;  // STATUS_SUCCESS after delivering the requested output
}
