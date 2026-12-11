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
#include "../guest_backing_lease.h"
#include "../physical_alias_span.h"
#include "../inflate_tokens.h"

#include <algorithm>
#include <cstdlib>

namespace kernel {

struct InflateGuestSpan {
    uint32_t address, bytes;
    uint64_t End() const noexcept { return uint64_t(address) + bytes; }
    bool Overlaps(InflateGuestSpan other) const noexcept {
        return address < other.End() && other.address < End();
    }
};

template<bool InputInEbp = false>
inline bool FoldInflateTokens(X86Context& ctx, uint8_t* base,
                              uint32_t stack_low, uint32_t stack_high, uint32_t masks_address) {
    constexpr uint32_t frame_size = 0x40;
    constexpr uint32_t largest_table = 1440 * 8;
    const InflateGuestSpan frame{ctx.esp, frame_size};
    if (!base || stack_low < mem::kStackBase || ctx.esp < stack_low ||
        frame.End() > stack_high || ctx.eax > 27 || masks_address % alignof(uint32_t))
        return false;

    const mem::BackingLease lease;
    if (lease.MappingToken().base != base || !lease.AllowsCommittedPrivate(frame.address, frame.bytes, true))
        return false;

    const uint32_t input_available = X86_MEM32(ctx.esp + 0x10);
    const uint32_t output_available = X86_MEM32(ctx.esp + 0x14);
    const uint32_t lit_mask = X86_MEM32(ctx.esp + 0x1c);
    const uint32_t dist_mask = X86_MEM32(ctx.esp + 0x2c);
    if (input_available < 10 || output_available < 258 || lit_mask > 511 || dist_mask > 511)
        return false;

    auto& input_cursor = InputInEbp ? ctx.ebp : ctx.edi;
    auto& output_cursor = InputInEbp ? ctx.edi : ctx.ebp;
    const InflateGuestSpan input{input_cursor, std::min(input_available, 32768u)};
    InflateGuestSpan literal_table{X86_MEM32(ctx.esp + 0x30), largest_table};
    InflateGuestSpan distance_table{X86_MEM32(ctx.esp + 0x34), largest_table};
    const InflateGuestSpan state{X86_MEM32(ctx.esp + 0x38), 0x38};
    const InflateGuestSpan stream{X86_MEM32(ctx.esp + 0x3c), 0x1c};
    const InflateGuestSpan masks{masks_address, 64};

    const auto private_range = [&](InflateGuestSpan range) {
        const bool user = range.address >= mem::kUserLow && range.End() <= mem::kUserHigh;
        const bool stack = range.address >= frame.End() && range.End() <= stack_high;
        return user || stack;
    };
    const auto readable = [&](InflateGuestSpan range) {
        if (private_range(range)) return lease.AllowsCommittedPrivate(range.address, range.bytes, false);
        return bool(lease.ObservePhysicalAllocation(range.address, range.bytes));
    };
    if (!readable(state) || !readable(input) || !readable(masks)) return false;

    const uint32_t window_begin = X86_MEM32(state.address + 0x28);
    const uint32_t window_end = X86_MEM32(state.address + 0x2c);
    if (window_end <= window_begin || window_end - window_begin > 32768 ||
        output_cursor < window_begin || uint64_t(output_cursor) + output_available > window_end)
        return false;
    const InflateGuestSpan window{window_begin, window_end - window_begin};
    const InflateGuestSpan output{output_cursor, output_available};
    if (frame.Overlaps(window) || !readable(window)) return false;
    // History may be read-only. Check write access only for the output span.
    if (private_range(window)) {
        if (!lease.AllowsCommittedPrivate(output.address, output.bytes, true)) return false;
    } else if (!lease.AllowsPhysicalWrite(output.address, output.bytes)) {
        return false;
    }

    const auto admit_table = [&](InflateGuestSpan& table, uint32_t mask) {
        if (readable(table)) return true;
        table.bytes = (mask + 1) * 8;
        return readable(table);
    };
    if (!admit_table(literal_table, lit_mask) || !admit_table(distance_table, dist_mask)) return false;

    const auto alias = temp_recomp::PhysicalAliasSpan::Make(
        mem::kContiguousBase, mem::kWriteCombineBase, mem::kPhysicalSize, output.address, output.bytes);
    using Relation = temp_recomp::PhysicalSpanRelation;
    const auto compare_output = [&](InflateGuestSpan other) {
        if (alias) return alias->Compare(other.address, other.bytes);
        return output.Overlaps(other) ? Relation::Overlaps : Relation::Disjoint;
    };
    for (auto other : {frame, input, literal_table, state, stream, masks})
        if (compare_output(other) != Relation::Disjoint) return false;
    for (auto other : {input, literal_table, distance_table, state, stream, masks}) {
        if (frame.Overlaps(other)) return false;
    }
    const auto distance_relation = compare_output(distance_table);
    if (distance_relation == Relation::Unknown) return false;
    if (distance_relation == Relation::Overlaps) {
        // The table and output are both inside a physical view when Compare
        // reports an overlap. Compare their normalized offsets in that case.
        const auto coordinate = [&](uint32_t address) {
            if (!alias) return address;
            return address - (address >= mem::kWriteCombineBase ? mem::kWriteCombineBase : mem::kContiguousBase);
        };
        distance_table.bytes = temp_recomp::InflateTablePrefix(
            coordinate(distance_table.address), distance_table.bytes, coordinate(output.address));
        if (!distance_table.bytes) return false;
    }

    const auto* table_masks = reinterpret_cast<const uint32_t*>(base + masks_address);
    for (uint32_t width = 0; width < 16; ++width)
        if (table_masks[width] != (1u << width) - 1) return false;
    const temp_recomp::InflateDecodeBuffers buffers{
        {base + input.address, input.bytes},
        {base + window.address, window.bytes},
        {base + literal_table.address, literal_table.bytes},
        {base + distance_table.address, distance_table.bytes},
        std::span<const uint32_t, 16>(table_masks, 16), lit_mask, dist_mask, output_available
    };
    const uint32_t cursor = output_cursor - window_begin;
    const auto result = temp_recomp::ConsumeInflateTokensImpl<InputInEbp>(buffers, ctx.edx, ctx.eax, cursor);
    if (result.output == cursor) return false;

    // Resume with the original outer-loop check. It sets the flags for the
    // original next-token, stream-end, and error paths.
    ctx.edx = result.hold;
    ctx.eax = result.bits;
    output_cursor = window_begin + result.output;
    ctx.ebx = 0;
    input_cursor = input.address + result.input;
    X86_MEM32(ctx.esp + 0x10) = input_available - result.input;
    X86_MEM32(ctx.esp + 0x14) = output_available - (result.output - cursor);
    X86_MEM32(ctx.esp + 0x18) = input_cursor;
    if (result.last_length) X86_MEM32(ctx.esp + 0x28) =
        InputInEbp && result.last_match_wrapped ? window_end : result.last_length;
    if (result.used_distance_subtable) X86_MEM32(ctx.esp + 0x20) = result.distance_subtable_width;
    using Copy = temp_recomp::InflateTokenResult::Copy;
    if (result.last_copy == Copy::Literal) {
        ctx.esi = literal_table.address + result.last_entry * 8;
        ctx.ecx = X86_MEM32(ctx.esp + 0x14);
    } else {
        ctx.esi = window_begin + result.source_end;
        if constexpr (InputInEbp) {
            ctx.ebx = (window_begin & 0xffffff00u) | result.last_byte;
            ctx.ecx = 0;
        } else {
            const uint32_t previous = result.last_copy == Copy::Linear ? window_begin
                : result.last_copy == Copy::Wrapped ? window_end : state.address;
            ctx.ecx = (previous & 0xffffff00u) | result.last_byte;
        }
    }
    return true;
}

inline bool NativeInflateTokensEnabled() noexcept {
    const char* value = std::getenv("TEMP_RECOMP_NATIVE_INFLATE_TOKENS");
    return !value || value[0] != '0' || value[1] != '\0';
}

template<bool InputInEbp = false>
inline bool TryFoldInflateTokens(X86Context& ctx, uint8_t* base, uint32_t masks_address) {
    const auto stack = GetOwnedGuestStack(ctx, base);
    if (!stack || !FoldInflateTokens<InputInEbp>(ctx, base, stack.low, stack.high, masks_address))
        return false;
    [[maybe_unused]] static const bool reported = [] {
        LOGR("native inflate tokens: decoded complete literals and matches");
        return true;
    }();
    return true;
}

} // namespace kernel
