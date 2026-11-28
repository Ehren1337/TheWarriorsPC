#pragma once

#include "crt_case_call.h"
#include "guest_stack_access.h"

namespace temp_recomp {
struct CrtLocalLookupPlan {
    uint32_t key_offset;
    uint32_t return_address;
    uint32_t stride;
    uint32_t stop;
    bool signed_limit;
};

enum class CrtLookupExit { Resume, Found, Exhausted };

template<CrtLocalLookupPlan Plan>
inline bool CrtLookupContinues(uint32_t cursor) {
    if constexpr (Plan.signed_limit) return int32_t(cursor) < int32_t(Plan.stop);
    return cursor < Plan.stop;
}

inline void StoreCrtLookupStackWord(uint8_t* base, uint32_t address, uint32_t value) {
    *reinterpret_cast<volatile x86_u32u*>(base + address) = value;
}

// Runs only in the untraced, structurally recognized ESI/EDI search loop.
// Keep guest stores and string reads in traversal order. Publish the register
// state before calling the original locale path or returning to translated code.
template<uint32_t Locale, X86Func* Original, CrtLocalLookupPlan Plan>
[[gnu::always_inline]] inline CrtLookupExit RunLocalCrtLookup(
    X86Context& __restrict ctx, uint8_t* base) {
    const auto stack = kernel::GetOwnedGuestStack(ctx, base);
    const uint32_t sp = ctx.esp;
    const uint32_t key = sp + Plan.key_offset;
    constexpr uint32_t depth = 28;
    if (!stack || sp < depth || sp - depth < stack.low || sp > stack.high ||
        key < stack.low || key >= stack.high)
        return CrtLookupExit::Resume;

    uint32_t cursor = ctx.esi;
    uint32_t index = ctx.edi;
    uint32_t eax = ctx.eax;
    uint32_t ecx;
    for (;;) {
        StoreCrtLookupStackWord(base, sp - 4, cursor);
        StoreCrtLookupStackWord(base, sp - 8, key);
        StoreCrtLookupStackWord(base, sp - 12, Plan.return_address);
        if (*reinterpret_cast<const volatile x86_u32u*>(kernel::g_base + Locale)) [[unlikely]] {
            ctx.esp = sp - 12;
            ctx.eax = eax;
            ctx.ecx = key;
            ctx.esi = cursor;
            ctx.edi = index;
            Original(ctx, base);
            ctx.esp += 8;
            if (ctx.eax == 0) return CrtLookupExit::Found;
            ctx.esi += Plan.stride;
            ++ctx.edi;
            return CrtLookupContinues<Plan>(ctx.esi) ? CrtLookupExit::Resume : CrtLookupExit::Exhausted;
        }

        StoreCrtLookupStackWord(base, sp - 16, ctx.ebp);
        StoreCrtLookupStackWord(base, sp - 20, index);
        StoreCrtLookupStackWord(base, sp - 24, cursor);
        StoreCrtLookupStackWord(base, sp - 28, ctx.ebx);
        const uint32_t first = X86_MEM32(sp - 8);
        const uint32_t second = X86_MEM32(sp - 4);
        const auto result = CompareGuestAsciiCase(base, first, second, uint8_t(key));
        eax = uint32_t(result.value);
        ecx = (key & 0xffffff00u) | result.cl;
        if (eax == 0) break;
        cursor += Plan.stride;
        ++index;
        if (!CrtLookupContinues<Plan>(cursor)) break;
    }

    ctx.eax = eax;
    ctx.ecx = ecx;
    ctx.esi = cursor;
    ctx.edi = index;
    return eax == 0 ? CrtLookupExit::Found : CrtLookupExit::Exhausted;
}
} // namespace temp_recomp

