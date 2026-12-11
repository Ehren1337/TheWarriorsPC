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

#include "cpu/x86_ops.h"
#include "../core/log.h"
#include "../guest_backing_lease.h"
#include "../guest_stack_access.h"
#include "../guest_memory_layout.h"
#include "../signed_vertex_quantization.h"

#include <atomic>
#include <bit>
#include <cstdlib>

namespace kernel {

inline bool NativeSignedVertexQuantizationEnabled() noexcept {
    const auto* setting = std::getenv("TEMP_RECOMP_NATIVE_SIGNED_VERTEX_QUANTIZATION");
    return !setting || (setting[0] == '1' && setting[1] == '\0');
}

// The caller owns the fully committed guest stack through thread execution.
[[gnu::always_inline]] inline bool FoldSignedVertexQuantization(X86Context& ctx, uint8_t* base,
    uint32_t stack_low, uint32_t stack_high, uint32_t continuation) {
    const uint32_t sp = ctx.esp;
    if ((ctx.fcw & 0xc00) != 0xc00 || ctx.top > 7 || sp < 64 ||
        sp > stack_high || stack_high - sp < 8) return false;
    const uint32_t frame = (sp - 52) & ~15u;
    if (frame < stack_low) return false;
    const mem::BackingLease backing;
    if (!backing.AllowsStackConversion(base, frame, sp, 8)) return false;

    const auto result = temp_recomp::QuantizeSignedVertex(X86_MEM32(sp + 4), ctx.eax);
    if (!result) return false;

    // The function and its CRT callee leave these values in the original
    // scratch frame, even after their stack pointers have returned.
    X86_MEM32(sp - 4) = result->scale;
    X86_MEM32(sp - 8) = ctx.esi;
    X86_MEM32(sp - 12) = ctx.edi;
    X86_MEM32(sp - 16) = continuation;
    X86_MEM32(sp - 20) = ctx.ebp;
    X86_MEM32(frame + 24) = result->scaled_bits;
    X86_MEM64(frame + 16) = uint64_t(int64_t(result->integer));
    if (result->integer) X86_MEM32(frame) = result->residue_bits;
    ctx.st[(ctx.top - 1) & 7] = result->residue;
    ctx.st[(ctx.top - 2) & 7] = double(result->integer);
    ctx.ecx = result->scale;
    ctx.edx = result->clamped;
    ctx.eax = result->packed;
    ctx.esp = sp + 4;
    return true;
}

inline constinit std::atomic<bool> signed_vertex_quantization_reported{false};

[[gnu::cold, gnu::noinline]] inline void ReportSignedVertexQuantization() {
    if (!signed_vertex_quantization_reported.exchange(true, std::memory_order_relaxed))
        LOGR("native signed vertex quantization: converted a stack-owned component");
}

[[gnu::always_inline]] inline bool TrySignedVertexQuantizationOnStack(
    X86Context& ctx, uint8_t* base, GuestStackRange stack, uint32_t continuation) {
    if (!stack || stack.low < mem::kStackBase ||
        !FoldSignedVertexQuantization(ctx, base, stack.low, stack.high, continuation))
        return false;
    if (!signed_vertex_quantization_reported.load(std::memory_order_relaxed)) [[unlikely]]
        ReportSignedVertexQuantization();
    return true;
}

[[gnu::always_inline]] inline bool TrySignedVertexQuantization(
    X86Context& ctx, uint8_t* base, uint32_t continuation) {
    return TrySignedVertexQuantizationOnStack(ctx, base, GetOwnedGuestStack(ctx, base), continuation);
}

// Bounded fast path for the original CRT conversion used by the vertex
// packer. The existing binary64 x87 model and its scratch stores are observable.
[[gnu::always_inline]] inline bool FoldTruncatingCrtX87(X86Context& ctx, uint8_t* base,
    uint32_t low, uint32_t high) {
#if defined(__SSE4_1__) && defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
    const uint32_t sp = ctx.esp;
    if (ctx.top > 7 || (ctx.fcw & 0xc00u) != 0xc00u || sp < 36 ||
        sp > high || high - sp < 4) return false;
    const uint32_t frame = (sp - 36) & ~15u;
    if (frame < low) return false;

    const uint32_t top = ctx.top;
    const double value = ctx.st[top];
    uint64_t raw = std::bit_cast<uint64_t>(value);
    __asm__ volatile("" : "+r"(raw));
    const auto exponent = uint32_t((raw >> 52) & 2047u);
    if (exponent >= 1054u) return false;
    // The original path owns fault order if the 24-bit residue store can trap.
    if (exponent >= 1023u && !(ctx.fcw & 0x300u) && !(_mm_getcsr() & _MM_MASK_INEXACT))
        return false;
    const mem::BackingLease backing;
    if (!backing.AllowsStackConversion(base, frame, sp, 0)) return false;

    int32_t integer = 0;
    if (exponent >= 1023u) {
        double rounded;
        __asm__ volatile("roundsd $11, %2, %0\n\tcvttsd2si %0, %1"
                         : "=&x"(rounded), "=r"(integer) : "x"(value));
    }
    const uint32_t narrowed = x87_store32(ctx, value);
    const double integral = double(integer);

    X86_MEM32(sp - 4) = ctx.ebp;
    X86_MEM32(frame + 24) = narrowed;
    X86_MEM64(frame + 16) = uint64_t(int64_t(integer));
    ctx.st[(top - 1u) & 7u] = integral;
    uint64_t converted = uint64_t(int64_t(integer));
    if (integer) {
        const double residue = x87_prec(ctx, value - integral);
        ctx.st[top] = residue;
        const uint32_t packed_residue = x87_store32(ctx, residue);
        X86_MEM32(frame) = packed_residue;

        const bool negative = (raw >> 63) != 0;
        const uint64_t fix = uint64_t(packed_residue ^ (negative ? 0x80000000u : 0u)) + 0x7fffffffu;
        ctx.ecx = uint32_t(fix);
        if (negative)
            converted += fix >> 32;
        else
            converted -= fix >> 32;
    }
    ctx.eax = uint32_t(converted);
    ctx.edx = uint32_t(converted >> 32);
    ctx.top = (top + 1u) & 7u;
    ctx.esp = sp + 4;
    return true;
#else
    (void)ctx;
    (void)base;
    (void)low;
    (void)high;
    return false;
#endif
}

// For a compiler-proved straight-line run. After an original call, no later
// conversion can reuse the range borrowed before that call.
class SignedVertexQuantizationStack {
public:
    SignedVertexQuantizationStack(bool enabled, const X86Context& ctx, const uint8_t* base) noexcept
        : stack_(enabled ? GetOwnedGuestStack(ctx, base) : GuestStackRange{}) {}

    [[gnu::always_inline]] bool TryTruncate(X86Context& ctx, uint8_t* base) {
        if (stack_ && stack_.low >= mem::kStackBase &&
            FoldTruncatingCrtX87(ctx, base, stack_.low, stack_.high)) return true;
        stack_ = {};
        return false;
    }

    [[gnu::always_inline]] bool Try(X86Context& ctx, uint8_t* base, uint32_t continuation) {
        if (TrySignedVertexQuantizationOnStack(ctx, base, stack_, continuation)) return true;
        stack_ = {};
        return false;
    }

private:
    GuestStackRange stack_;
};

} // namespace kernel
