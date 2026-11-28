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
#include "../guest_stack_access.h"
#include "../guest_memory_layout.h"
#include "../decimal_digits.h"

#include <array>
#include <cstdlib>
#include <cstring>

namespace kernel {

inline bool NativeDecimalPrefixEnabled() noexcept {
    const char* setting = std::getenv("TEMP_RECOMP_NATIVE_DECIMAL_PREFIX");
    return !setting || (setting[0] == '1' && setting[1] == '\0');
}

inline bool NativeDecimalNormalizationEnabled() noexcept {
    const char* setting = std::getenv("TEMP_RECOMP_NATIVE_DECIMAL_NORMALIZATION");
    return !setting || (setting[0] == '1' && setting[1] == '\0');
}

inline bool NativeDecimalProductEnabled() noexcept {
    const char* setting = std::getenv("TEMP_RECOMP_NATIVE_DECIMAL_PRODUCT");
    return setting && setting[0] == '1' && setting[1] == '\0';
}

// The compiler identifies the complete routine and its three callees. The
// selected prefix runs only on disjoint storage in the current thread's
// committed stack. Replaying the final step rewrites every scratch word.


inline constexpr uint32_t decimal_caller_offset = 20;

inline bool OwnsDecimalStackFrame(const X86Context& ctx, uint32_t stack_low,
                                   uint32_t stack_high) noexcept {
    constexpr uint32_t scratch_below_frame = 88;
    const uint32_t frame = ctx.ebp;
    return !ctx.df && stack_low < stack_high && uint64_t(stack_low) + scratch_below_frame <= frame &&
        uint64_t(frame) + decimal_caller_offset <= stack_high && ctx.esp == frame - 28;
}

inline bool FoldDecimalPrefixInStack(X86Context& ctx, uint8_t* base,
                                 uint32_t stack_low, uint32_t stack_high) noexcept {
    if (!OwnsDecimalStackFrame(ctx, stack_low, stack_high)) return false;
    const uint32_t frame=ctx.ebp;

    const uint32_t count=X86_MEM32(frame+16);
    const uint32_t source=X86_MEM32(frame+8);
    const uint32_t output=ctx.ebx;
    const uint32_t caller_first=frame+decimal_caller_offset;
    if (count<2 || count>24 || source<caller_first || output<caller_first ||
        uint64_t(source)+count>stack_high || uint64_t(output)+12>stack_high)
        return false;
    if (source<output+12 && output<source+count) return false;

    const auto prefix=temp_recomp::FoldDecimalPrefix({base+source,count});
    if (!prefix) return false;
    std::memcpy(base+output,prefix->data(),12);
    X86_MEM32(frame+8)=source+count-1;
    X86_MEM32(frame+16)=1;
    return true;
}

inline bool FoldDecimalNormalizationInStack(X86Context& ctx, uint8_t* base,
                                            uint32_t stack_low, uint32_t stack_high) noexcept {
    if (!OwnsDecimalStackFrame(ctx, stack_low, stack_high) || ctx.esi != 0x8000u)
        return false;

    std::array<uint32_t, 3> words;
    const uint32_t output = ctx.ebx;
    if (output < ctx.ebp + decimal_caller_offset || uint64_t(output) + sizeof(words) > stack_high)
        return false;

    std::memcpy(words.data(), base + output, sizeof(words));
    const auto prefix = temp_recomp::FoldDecimalNormalization(words);
    if (!prefix) return false;

    std::memcpy(base + output, prefix->words.data(), sizeof(words));
    X86_MEM32(ctx.ebp - 4) += prefix->skipped_shifts * 0xffffu;
    return true;
}


// A thread reference owns the committed stack for the entire guest call.
inline void TryFoldStackDecimalPrefix(X86Context& ctx, uint8_t* base) {
    const auto stack = GetOwnedGuestStack(ctx, base);
    if (!stack || !FoldDecimalPrefixInStack(ctx, base, stack.low, stack.high))
        return;
    [[maybe_unused]] static const bool reported = [] {
        LOGR("native decimal prefix: processed digits on the original stack");
        return true;
    }();
}

inline void TryFoldStackDecimalNormalization(X86Context& ctx, uint8_t* base) {
    const auto stack = GetOwnedGuestStack(ctx, base);
    if (!stack || !FoldDecimalNormalizationInStack(ctx, base, stack.low, stack.high))
        return;
    [[maybe_unused]] static const bool reported = [] {
        LOGR("native decimal normalization: combined leading shifts on the original stack");
        return true;
    }();
}

inline bool FoldDecimalProductInStack(X86Context& ctx, uint8_t* base,
                                      uint32_t stack_low, uint32_t stack_high) noexcept {
    constexpr uint32_t scratch_bytes = 68;
    constexpr uint32_t argument_end = 16;
    constexpr uint32_t operand_bytes = 12;
    const uint32_t frame = ctx.ebp;
    if (ctx.df || stack_low >= stack_high || uint64_t(stack_low) + scratch_bytes > frame ||
        uint64_t(frame) + argument_end > stack_high || ctx.esp != frame - 48)
        return false;

    const auto on_caller_stack = [&](uint32_t address) {
        return address >= frame + argument_end && uint64_t(address) + operand_bytes <= stack_high;
    };
    if (!on_caller_stack(ctx.esi)) return false;
    if (!on_caller_stack(ctx.ebx)) {
        // The original path already read the exponent at operand + 10. Only
        // admit the other bytes on that same committed page outside this stack.
        const uint64_t end = uint64_t(ctx.ebx) + operand_bytes;
        if (end > 0x80000000u || (ctx.ebx & 0xfffu) > 4096 - operand_bytes ||
            (end > stack_low && ctx.ebx < stack_high) || !mem::IsCommitted(ctx.ebx))
            return false;
    }

    std::array<uint16_t, 5> left, right;
    std::memcpy(left.data(), base + ctx.esi, sizeof(left));
    std::memcpy(right.data(), base + ctx.ebx, sizeof(right));
    const auto product = temp_recomp::FoldDecimalProductColumns(left, right);
    std::memcpy(base + frame - 0x24, product.data(), sizeof(product));
    X86_MEM32(frame - 0x10) = 4;
    X86_MEM32(frame - 4) = frame - 0x18;
    X86_MEM32(frame + 12) = 1;
    return true;
}

inline void TryFoldStackDecimalProduct(X86Context& ctx, uint8_t* base) {
    const auto stack = GetOwnedGuestStack(ctx, base);
    if (!stack || !FoldDecimalProductInStack(ctx, base, stack.low, stack.high)) return;
    [[maybe_unused]] static const bool reported = [] {
        LOGR("native decimal product: combined four leading columns on the original stack");
        return true;
    }();
}

}  // namespace kernel
