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
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <span>
#include "guest_call_execution.h"
#include "guest_coroutines.h"
#include "guest_time.h"
#include <unordered_set>
#include <vector>

#include "core/guest_execution_scope.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "guest_dispatch.h"
#include "guest_kernel_memory.h"
#include "guest_memory.h"
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
#include "core/callback_capture_scope.h"
#endif

#ifdef _WIN32
#include <intrin.h>
#else
#include <x86intrin.h>
#endif

#if TEMP_RECOMP_SPLIT_FUNCTION_MAP
extern const temp_recomp::GeneratedFunctionMap<X86Func*> X86GeneratedFunctionMap;
#endif

namespace {

temp_recomp::GuestDispatchIndex<X86Func*> g_guest_dispatch;
constinit temp_recomp::KernelExportTable<kernel::KernelFn> g_exports(
    mem::kKernelDataBase + 0x1000, mem::kKernelDataBase + mem::kKernelDataSize);
temp_recomp::HostThunkTable<X86Func*> g_host_thunks;

}  // namespace

namespace dispatch {

void Init() {
    size_t continuations = 0;
    while (X86Continuations[continuations]) ++continuations;
#if TEMP_RECOMP_SPLIT_FUNCTION_MAP
    const size_t functions = X86GeneratedFunctionMap.functions.size();
    g_guest_dispatch.ResetGenerated(X86CodeBase, X86CodeEnd, X86GeneratedFunctionMap,
        std::span(X86Continuations, continuations));
#else
    size_t functions = 0;
    while (X86FuncMappings[functions].host) ++functions;
    g_guest_dispatch.Reset(X86CodeBase, X86CodeEnd,
        std::span(X86FuncMappings, functions),
        std::span(X86Continuations, continuations), true);
#endif
    LOGI("dispatch storage: compact table %zu bytes, %zu mapped functions",
         g_guest_dispatch.FunctionStorageBytes(), functions);
    LOGI("dispatch: %zu functions over %08X..%08X", functions, X86CodeBase, X86CodeEnd);
}

X86Func* Find(uint32_t guest) {
    return g_guest_dispatch.Find(guest);
}

std::vector<X86Func*> HostFunctions() {
    std::vector<X86Func*> functions;
#if TEMP_RECOMP_SPLIT_FUNCTION_MAP
    functions.assign(X86GeneratedFunctionMap.functions.begin(), X86GeneratedFunctionMap.functions.end());
#else
    for (auto* mapping = X86FuncMappings; mapping->host; ++mapping) functions.push_back(mapping->host);
#endif
    return functions;
}

uint32_t HostThunk(X86Func* fn) { return g_host_thunks.Register(fn); }
uint32_t KernelThunkAddress(uint32_t ordinal) { return temp_recomp::KernelThunkAddress(ordinal); }

}  // namespace dispatch

void x86_icall(X86Context& ctx, uint8_t* base, uint32_t target) {
    temp_recomp::DispatchGuestIndirect(ctx, base, target, g_guest_dispatch, g_host_thunks,
        [base](uint32_t address) { return X86_MEM32(address); }, x86_kernel,
        [](X86Context& ctx, uint32_t target) __attribute__((always_inline)) {
            uint32_t ret = kernel::R32(ctx.esp);
            LOGE("indirect call to %08X has no recompiled function (return address %08X, esp %08X)", target, ret, ctx.esp);
            LOGE("add 0x%X to [functions] in the image's config/*.toml and rebuild", target);
            x86_trap(ctx, ret, "indirect call to unknown code");
        });
}

namespace {
thread_local temp_recomp::GuestCoroutines t_coroutines;
}

void x86_coroutine_call(X86Context& ctx, uint8_t* base, uint32_t target) {
    t_coroutines.Start(ctx, base, target, x86_icall);
}

void x86_coroutine_point(X86Context& ctx, uint32_t continuation) { t_coroutines.Point(ctx, continuation); }

void x86_switch_ret(X86Context& ctx, uint8_t* base, uint32_t bytes) {
    const uint32_t target = X86_MEM32(ctx.esp), esp = ctx.esp + 4 + bytes;
    if (!g_guest_dispatch.IsContinuation(target)) {
        ctx.esp = esp;
        return;
    }
    t_coroutines.Transfer(ctx, base, target, esp, [](X86Context& ctx, uint8_t* base, const X86Resume& r) {
        if (!g_guest_dispatch.Find(r.target)) x86_trap(ctx, r.target, "coroutine return to code that is no continuation");
        x86_resume(ctx, base, r);
    });
}

void x86_resume(X86Context& ctx, uint8_t* base, const X86Resume& r) {
    static const bool trace=[] {const char*v=std::getenv("TEMP_RECOMP_TRACE_EXCEPTIONS");return v&&std::strcmp(v,"1")==0;}();
    static std::atomic<unsigned> count{0};
    if(trace&&count.fetch_add(1,std::memory_order_relaxed)<32)
        LOGR("guest continuation: target %08X saved_esp %08X ebp %08X",r.target,r.esp,ctx.ebp);
    temp_recomp::ResumeGuestContinuation(ctx, base, r, g_guest_dispatch);
}

void x86_kernel(X86Context& ctx, uint8_t* base, uint32_t ordinal) {
#if TEMP_RECOMP_PRODUCER_INPUT_CAPTURE
    if(auto*scope=temp_recomp::CallbackCaptureScope::Current())scope->KernelServiceEntered(ordinal);
#endif
    temp_recomp::DispatchGuestKernel(ctx, base, ordinal, g_exports,
        [](X86Context& ctx, uint32_t ordinal) __attribute__((always_inline)) {
            LOGE("kernel export %u (%s) is not implemented, return address %08X", ordinal,
                kernel::ExportName(ordinal), kernel::R32(ctx.esp));
            x86_trap(ctx, kernel::R32(ctx.esp), "unimplemented kernel export");
        });
}

namespace kernel {

void RegisterExport(uint32_t ordinal, const char* name, KernelFn fn) {
    if (!g_exports.RegisterFunction(ordinal, name, fn))
        throw std::out_of_range("Xbox kernel export ordinal is out of range");
}

uint32_t RegisterData(uint32_t ordinal, const char* name, uint32_t size) {
    const uint32_t address = g_exports.RegisterData(ordinal, name, size);
    if (!address) throw std::out_of_range("Xbox kernel data export does not fit its reserved range");
    return address;
}

uint32_t DataAddress(uint32_t ordinal) { return g_exports.DataAddress(ordinal); }
const char* ExportName(uint32_t ordinal) {
    const auto name = g_exports.RegisteredName(ordinal);
    return name ? name : OrdinalName(ordinal);
}
bool ExportMatches(uint32_t ordinal, KernelFn function) { return g_exports.Matches(ordinal, function); }
bool HasExport(uint32_t ordinal) { return g_exports.HasExport(ordinal); }

uint32_t CallGuest(X86Context& ctx, uint32_t fn, const uint32_t* args, size_t count) {
    if (auto* gate = temp_recomp::GuestCpuGate::Active()) [[unlikely]] gate->call_guest();
#if TEMP_RECOMP_GUEST_EXECUTION_TRACKING
    [[maybe_unused]] const auto executing = guest_execution::Enter();
#endif
    return temp_recomp::CallGuestFromHost(ctx, fn, args, count, W32,
        [](X86Context& ctx, uint32_t fn) { x86_icall(ctx, g_base, fn); });
}

}  // namespace kernel

namespace kernel {
// return addresses found on the guest stack, the cheapest way to place a guest event
void LogGuestStack(X86Context& ctx, int words) {
    LOGE("  eax %08X ecx %08X edx %08X ebx %08X esp %08X ebp %08X esi %08X edi %08X", ctx.eax, ctx.ecx, ctx.edx, ctx.ebx,
         ctx.esp, ctx.ebp, ctx.esi, ctx.edi);
    for (int i = 0; i < words; i++) {
        uint32_t a = ctx.esp + uint32_t(i) * 4;
        if (!mem::IsCommitted(a)) break;
        uint32_t v = R32(a);
        if (v >= X86CodeBase && v < X86CodeEnd) LOGE("  [esp+%03X] %08X", i * 4, v);
    }
}
}  // namespace kernel

void x86_trap(X86Context& ctx, uint32_t va, const char* what) {
    LOGE("guest trap at %08X: %s", va, what);
    kernel::LogGuestStack(ctx, 64);
    logx::Flush();
#ifdef _WIN32
    __debugbreak();
#endif
    std::abort();
}

uint32_t x86_trace(X86Context& ctx, uint32_t va, uint32_t ret) {
    using kernel::R32;
    if (!ret) {
        ret = R32(ctx.esp);
        LOGI("trace %08X from %08X (%08X, %08X, %08X, %08X) ecx %08X", va, ret, R32(ctx.esp + 4), R32(ctx.esp + 8),
             R32(ctx.esp + 12), R32(ctx.esp + 16), ctx.ecx);
    } else {
        LOGI("trace %08X returned %08X to %08X", va, ctx.eax, ret);
    }
    return ret;
}

void x86_priv(X86Context& ctx, uint32_t va, const char* what) {
    static std::mutex m;
    static std::unordered_set<uint32_t> seen;
    std::lock_guard<std::mutex> lock(m);
    if (seen.insert(va).second) LOGW("privileged instruction %s at %08X ignored", what, va);
    (void)ctx;
}

// the guest measured time against a 733.33 MHz time stamp counter
uint64_t x86_rdtsc() {
    return temp_recomp::HostGuestClock::TimeStampCounter();
}

void x86_cpuid(X86Context& ctx) {
    switch (ctx.eax) {
        case 0:
            ctx.eax = 2;
            ctx.ebx = 0x756E6547;  // GenuineIntel
            ctx.edx = 0x49656E69;
            ctx.ecx = 0x6C65746E;
            break;
        case 1:
            ctx.eax = 0x0000068A;  // family 6 model 8, Pentium III Coppermine
            ctx.ebx = 0;
            ctx.ecx = 0;
            ctx.edx = 0x0383F9FF;  // fpu tsc cx8 cmov mmx fxsr sse
            break;
        default:
            ctx.eax = ctx.ebx = ctx.ecx = ctx.edx = 0;
            break;
    }
}
