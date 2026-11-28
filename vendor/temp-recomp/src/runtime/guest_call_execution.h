// Guest call execution carried forward from the modified XboxXBERecomp
// runtime/cpu/dispatch.cpp, including project saved-stack continuation handling.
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

#include "guest_dispatch_index.h"
#include "kernel_call_targets.h"
#include "x86_guest_context.h"

#include <cstddef>

namespace temp_recomp {

template<class ReadStack, class CallKernel, class UnknownCall>
inline void DispatchGuestIndirect(X86Context& ctx, uint8_t* base, uint32_t target,
                                  const GuestDispatchIndex<X86Func*>& code,
                                  HostThunkTable<X86Func*>& host,
                                  ReadStack read_stack, CallKernel call_kernel, UnknownCall unknown) {
    ctx.last_icall = target;
    if (code.IsContinuation(target)) {
        const int32_t offset = code.ResumeStackOffset(target);
        const uint32_t esp = offset ? read_stack(ctx.ebp + offset) : ctx.esp;
        throw X86Resume{target, esp};
    }
    if (X86Func* function = code.Find(target)) {
        function(ctx, base);
        return;
    }
    const uint32_t ordinal = KernelThunkOrdinal(target);
    if (ordinal != kKernelExportCount) {
        call_kernel(ctx, base, ordinal);
        return;
    }
    if (X86Func* function = host.Find(target)) {
        function(ctx, base);
        return;
    }
    unknown(ctx, target);
}

inline void ResumeGuestContinuation(X86Context& ctx, uint8_t* base, const X86Resume& resume,
                                    const GuestDispatchIndex<X86Func*>& code) {
    ctx.esp = resume.esp;
    code.Find(resume.target)(ctx, base);
}

template<class MissingExport>
inline void DispatchGuestKernel(X86Context& ctx, uint8_t* base, uint32_t ordinal,
                                const KernelExportTable<X86Func*>& exports, MissingExport missing) {
    if (const auto function = exports.FindFunction(ordinal)) {
        function(ctx, base);
        return;
    }
    missing(ctx, ordinal);
}

template<class WriteStack, class Call>
inline uint32_t CallGuestFromHost(X86Context& ctx, uint32_t target, const uint32_t* args,
                                 std::size_t count, WriteStack write_stack, Call call) {
    struct {
        uint32_t eax, ecx, edx, ebx, esi, edi, ebp;
    } saved{ctx.eax, ctx.ecx, ctx.edx, ctx.ebx, ctx.esi, ctx.edi, ctx.ebp};
    const uint32_t esp = ctx.esp;
    for (const uint32_t* p = args + count; p != args;) {
        ctx.esp -= 4;
        write_stack(ctx.esp, *--p);
    }
    ctx.esp -= 4;
    // The generated guest call returns through the host stack.
    write_stack(ctx.esp, 0xFFFFFFF0u);
    call(ctx, target);
    const uint32_t result = ctx.eax;
    // On normal return only these registers are restored. An unwind transfers
    // the current guest state to the handler without restoring this host frame.
    ctx.eax = saved.eax;
    ctx.ecx = saved.ecx;
    ctx.edx = saved.edx;
    ctx.ebx = saved.ebx;
    ctx.esi = saved.esi;
    ctx.edi = saved.edi;
    ctx.ebp = saved.ebp;
    ctx.esp = esp;
    return result;
}

} // namespace temp_recomp
