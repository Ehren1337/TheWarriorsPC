#pragma once

#include "cpu/x86_ops.h"
#include "../core/log.h"
#include "../guest_dispatch.h"
#include "../guest_stack_access.h"

#include <atomic>
#include <bit>

namespace kernel {

struct UnitRemainderBindings {
    uint32_t descriptor, classes, save_mode, status_mode, leaf, status_return;
};

inline bool NativeUnitRemainderEnabled() {
    const char* setting = std::getenv("TEMP_RECOMP_NATIVE_UNIT_REMAINDER");
    return !setting || (setting[0] == '1' && setting[1] == '\0');
}

inline constinit std::atomic<bool> native_unit_remainder_reported{false};

[[gnu::cold, gnu::noinline]] inline void ReportNativeUnitRemainder() {
    if (!native_unit_remainder_reported.exchange(true, std::memory_order_relaxed))
        LOGR("native unit remainder: completed the original normal-input CRT arm");
}

[[gnu::always_inline]] inline bool TryNativeUnitRemainder(X86Context& ctx, uint8_t* base,
                                                         UnitRemainderBindings binding) {
    if (ctx.top > 7 || !(ctx.fcw & 0x20u)) return false;
    const double divisor = X87_ST(0), dividend = X87_ST(1);
    const auto raw = std::bit_cast<uint64_t>(dividend);
    const auto exponent = (raw >> 52) & 2047u;
    if (std::bit_cast<uint64_t>(divisor) != (uint64_t{1023} << 52) || !exponent || exponent == 2047u)
        return false;

    const auto stack = GetOwnedGuestStack(ctx, base);
    const uint32_t sp = ctx.esp;
    if (!stack || sp < stack.low || sp - stack.low < 0x2dc || sp > stack.high ||
        stack.high - sp < 4 || !(_mm_getcsr() & (1u << 12))) return false;
    const auto negative = uint32_t(raw >> 63);
    const auto slot = binding.descriptor + 16;
    if (X86_MEM8(binding.descriptor + 14) == 5 || X86_MEM8(binding.classes + 8) != 0 ||
        X86_MEM8(binding.classes + 8 + 4 * negative) != 0 || X86_MEM32(slot) != binding.leaf)
        return false;

    // The native arm can leave the intermediate writes private to the owned
    // stack and return the exact scratch contents, including the final return PC.
    const uint32_t frame = sp - 4;
    X86_MEM32(frame) = ctx.ebp;
    X86_MEM32(frame - 0x2d4) = ctx.ebx;
    X86_MEM16(frame - 0xa4) = ctx.fcw;
    if (X86_MEM32(binding.save_mode) == 0) {
        X86_MEMF64(frame - 0x86) = dividend;
        X86_MEMF64(frame - 0x7e) = divisor;
    }
    X86_MEM16(frame - 0xa2) = 0x133f;
    X86_MEM32(frame - 0x94) = binding.descriptor;
    ctx.fsw = uint16_t((ctx.fsw & ~0x4700u) | (negative ? 0x0600u : 0x0400u));
    X86_MEM16(frame - 0xa0) = x87_status(ctx);
    X86_MEM8(frame - 0x90) = 0;

    const double result = exponent < 1023u ? dividend : std::fmod(dividend, divisor);
    ctx.fsw &= ~0x400u;
    ctx.eax = x87_status(ctx);
    X87_ST(0) = result;
    X87_ST(1) = result;
    x87_pop(ctx);
    X86_MEM8(frame - 0x2c8) |= 3;
    X86_MEM32(frame - 0x2d8) = binding.status_return;
    if (X86_MEM32(binding.status_mode) == 0) {
        X86_MEMF64(frame - 0x2d0) = result;
        ctx.eax = ctx.fcw & 0x20u;
    }
    ctx.last_icall = binding.leaf;
    ctx.edx = binding.descriptor;
    ctx.ecx = negative << 10;
    // The classifier saved the flags from adding sixteen to the descriptor.
    ctx.cf = slot < binding.descriptor;
    ctx.of = ((slot ^ binding.descriptor) & ~binding.descriptor) >> 31;
    ctx.zf = slot == 0;
    ctx.sf = slot >> 31;
    ctx.pf = X86_PARITY(slot);
    ctx.esp = sp + 4;
    if (!native_unit_remainder_reported.load(std::memory_order_relaxed)) [[unlikely]]
        ReportNativeUnitRemainder();
    return true;
}

} // namespace kernel
