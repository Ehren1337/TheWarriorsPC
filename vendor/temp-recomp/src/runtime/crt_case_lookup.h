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

// The search branches on equality. Keep the deciding bytes so a skipped
// mismatch need not calculate its signed result or the guest CL update.
// Equal results keep the last CL update from a case-only difference.
struct CrtLookupComparison {
    uint8_t a = 0, b = 0, cl = 0;
    bool equal = true;

    bool Equal() const noexcept { return equal; }

    AsciiCaseCompareResult Resolve() const noexcept {
        if (Equal()) return {0, cl};
        static constexpr auto fold = [] {
            std::array<uint16_t, 256> table{};
            for (unsigned c = 0; c < table.size(); ++c) {
                const unsigned delta = c >= 'A' && c <= 'Z' ? 32u : 0u;
                table[c] = uint16_t((delta << 8) | (c + delta));
            }
            return table;
        }();
        const unsigned first = fold[a];
        const int difference = int(uint8_t(first)) - int(uint8_t(fold[b]));
        return {1 | (difference >> 31), uint8_t(first >> 8)};
    }
};

inline CrtLookupComparison CompareLookupAsciiCase(const volatile uint8_t* base,
    uint32_t first, uint32_t second, uint8_t cl) {
    for (;;) {
        const uint8_t b = base[second++];
        const uint8_t a = base[first++];
        // ASCII case can only change bit 5. Differences in any other bit
        // decide the comparison before either byte needs folding.
        const unsigned difference = a ^ b;
        if (difference & 0xdfu) return {a, b, 0, false};
        if (!difference) {
            if (!b) return {0, 0, cl};
            continue;
        }
        const unsigned lower = a | 32u;
        if (lower - 'a' >= 26) return {a, b, 0, false};
        cl = uint8_t(lower - a);
    }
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

    auto* const frame = base + sp;
    const auto stack_word = [frame](int offset) {
        return reinterpret_cast<x86_u32u*>(frame + offset);
    };
    const auto store = [stack_word](int offset, uint32_t value) {
        *static_cast<volatile x86_u32u*>(stack_word(offset)) = value;
    };
    const auto* const locale = reinterpret_cast<const volatile x86_u32u*>(kernel::g_base + Locale);
    const uint32_t saved_ebp = ctx.ebp;
    const uint32_t saved_ebx = ctx.ebx;
    uint32_t cursor = ctx.esi;
    uint32_t index = ctx.edi;
    CrtLookupComparison comparison{};
    bool compared = false;
    for (;;) {
        store(-4, cursor);
        store(-8, key);
        store(-12, Plan.return_address);
        if (*locale) [[unlikely]] {
            ctx.esp = sp - 12;
            if (compared) ctx.eax = uint32_t(comparison.Resolve().value);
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

        store(-16, saved_ebp);
        store(-20, index);
        store(-24, cursor);
        store(-28, saved_ebx);
        const uint32_t first = *stack_word(-8);
        const uint32_t second = *stack_word(-4);
        comparison = CompareLookupAsciiCase(base, first, second, uint8_t(key));
        compared = true;
        if (comparison.Equal()) break;
        cursor += Plan.stride;
        ++index;
        if (!CrtLookupContinues<Plan>(cursor)) break;
    }

    const auto result = comparison.Resolve();
    ctx.eax = uint32_t(result.value);
    ctx.ecx = (key & 0xffffff00u) | result.cl;
    ctx.esi = cursor;
    ctx.edi = index;
    return result.value == 0 ? CrtLookupExit::Found : CrtLookupExit::Exhausted;
}
} // namespace temp_recomp
