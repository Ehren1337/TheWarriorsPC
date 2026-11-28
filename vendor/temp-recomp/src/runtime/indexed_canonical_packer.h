#pragma once

#include "binary32_operand_bounds.h"
#include "cpu/x86_context.h"
#include "guest_write_quiescence.h"
#include "host_write_exclusion.h"
#include "indexed_deferred_packer.h"
#include "indexed_packer_continuation.h"
#include "indexed_packer_rows.h"

#include <algorithm>
#include <array>
#include <immintrin.h>
#include <new>

namespace temp_recomp {

struct IndexedCanonicalPackerLayout {
    const IndexedPackerBindingRecipe& recipe;
    const IndexedPackerContinuationLayout& effects;
    IndexedPackerInputBounds bounds;
    IndexedPackerRows rows;
    uint32_t coefficient;
    X86Func* reduced;
    bool (*original_links)() noexcept;
};

namespace indexed_packer_detail {

// Some conversion paths leave the helper's private residual word untouched.
// The retained rows must write it at least once to replace any skipped store.
inline bool WritesResidual(uint32_t bits, unsigned rounding) noexcept {
    const auto color = ScaleColor(bits);
    if (!color.significand) return false;
    if ((rounding == 1 && color.negative) || (rounding == 2 && !color.negative)) return true;
    const int alignment = color.shift - (rounding == 0);
    if (alignment < 0) return true;
    if (alignment >= 64) return false;
    const uint64_t threshold = uint64_t(1) << alignment;
    return rounding == 0 ? color.significand > threshold : color.significand >= threshold;
}

// The layout comes from the proved row encoder and reduced body for this
// exact call. The caller covers every guest observer with the execution
// domain and admits out-of-domain host access through the bound host gate.
// This never enters the dispatcher. Only the finite decoded body and its
// original arithmetic helper may run while the captured domains are held.
// False leaves guest state untouched. The caller then runs the full original.
template<bool Defer>
struct CanonicalPacker {
    static bool Run(X86Context&, const IndexedCanonicalPackerLayout&, const IndexedBankBinding&,
                    const mem::PhysicalAllocationOwner&, GuestWriteQuiescence&, HostWriteExclusion&,
                    uint32_t packet_limit = 0, IndexedDeferredPublication* publication = nullptr);
};

template<bool Defer>
bool CanonicalPacker<Defer>::Run(
    X86Context& ctx, const IndexedCanonicalPackerLayout& layout,
    const IndexedBankBinding& acquired, const mem::PhysicalAllocationOwner& owner,
    GuestWriteQuiescence& guest, HostWriteExclusion& host,
    uint32_t packet_limit, IndexedDeferredPublication* publication) {
    const auto& recipe = layout.recipe;
    const auto rows = layout.rows;
    // The lowered x87 operations use the same binary64 arithmetic for both
    // control words and still read the rounding mode from ctx.fcw.
    const auto x87_control = ctx.fcw & ~0x0c00u;
    // Omitted arithmetic can set the host precision flag. Keep the original
    // path when the flag is clear, and preserve all preexisting sticky flags.
    if (!layout.reduced || !layout.original_links || !layout.original_links() ||
        (x87_control != 0x027fu && x87_control != 0x023au) ||
        !HostSseStatusAlreadyCovered(_mm_getcsr(), 0x1f80u, 0x20u) ||
        !ValidRows(rows) || rows.source_stride != recipe.entry.source_row_stride ||
        rows.packed_stride != recipe.bank.vertex_stride) return false;

    const mem::BackingLease backing;
    const auto mapping = backing.MappingToken();
    constexpr uint64_t guest_bytes = uint64_t(1) << 32;
    if (!mapping || guest_bytes > SIZE_MAX || !host.IsBoundCovering(mapping.base, size_t(guest_bytes)))
        return false;
    if constexpr (Defer) {
        if (!guest.Observes(publication->Observer()) || !host.Observes(publication->Observer()) ||
            publication->Current(backing)) return false;
    }
    const auto guest_capture = guest.TryCapture();
    if (!guest_capture) return false;
    const auto host_capture = host.TryCapture();
    if (!host_capture) return false;

    const std::array registers{ctx.eax, ctx.ecx, ctx.edx, ctx.ebx, ctx.esp, ctx.ebp, ctx.esi, ctx.edi};
    auto call = InspectIndexedPackerCall(backing, recipe.bank, recipe.entry, layout.bounds,
                                         acquired, owner, registers, ctx.fs_base);
    if (!call) return false;
    const auto continuation = InspectIndexedPackerContinuation(backing, *call, recipe, layout.effects,
                                                              ctx.esp, ctx.fs_base);
    if (!continuation) return false;
    const bool coefficient_checked = std::ranges::any_of(layout.effects.uniforms, [&](IndexedGuestRange uniform) {
        return uniform.address == layout.coefficient && uniform.bytes == sizeof(uint32_t);
    });
    if (!coefficient_checked || LoadWord(mapping.base + layout.coefficient) != 0x437f0000u) return false;

    auto* base = mem::Base();
    const auto* source = base + call->source;
    const size_t column_stride = recipe.entry.source_record_stride;
    if constexpr (!Defer) {
        const auto limit = *Binary32MagnitudeLimit::Make(0x55800000u);
        const size_t color_bytes = size_t(call->rows) * rows.source_stride - rows.color_source;
        for (uint32_t column = 0; column < call->columns; ++column) {
            const auto* colors = source + column * column_stride + rows.color_source;
            if (!limit.ContainsRowPrefixes<3>({colors, color_bytes}, call->rows, rows.source_stride)) return false;
        }
    }
    const uint32_t first_retained = call->rows >= 4 ? (call->rows / 4 - 1) * 4 : 0;
    const auto* final_source = source + (call->columns - 1) * column_stride;
    const unsigned rounding = (ctx.fcw >> 10) & 3u;
    bool residual_written = false;
    for (uint32_t row = first_retained; row < call->rows && !residual_written; ++row) {
        const auto* colors = final_source + size_t(row) * rows.source_stride + rows.color_source;
        for (unsigned lane = 0; lane < 3; ++lane)
            residual_written |= WritesResidual(LoadWord(colors + 4 * lane), rounding);
    }
    if (!residual_written) return false;

    std::shared_ptr<IndexedDeferredPacker> pending;
    if constexpr (Defer) {
        try {
            auto snapshot = IndexedPackerSnapshot::Capture(backing, *call, recipe.entry, rows,
                layout.coefficient, rounding, continuation->indices.bytes / sizeof(uint16_t), packet_limit);
            if (!snapshot) return false;
            const uint32_t omitted = (call->columns - 1) * call->rows + first_retained;
            pending.reset(new IndexedDeferredPacker(recipe, *call, std::move(*snapshot), omitted, rows.packed_stride));
        } catch (const std::bad_alloc&) {
            return false;
        }
    } else {
        auto* destination = base + call->append.address;
        const auto fixed = MatchFixedRows(rows);
        for (uint32_t column = 0; column < call->columns; ++column) {
            const uint32_t count = column + 1 == call->columns ? first_retained : call->rows;
            const auto* row = source + column * column_stride;
            if (fixed) {
                fixed(destination, row, count);
                destination += size_t(count) * rows.packed_stride;
                continue;
            }
            for (uint32_t index = 0; index < count; ++index) {
                PackRow(destination, row, rows);
                row += rows.source_stride;
                destination += rows.packed_stride;
            }
        }
    }

    ctx.esp -= sizeof(uint32_t);
    std::memcpy(base + ctx.esp, &recipe.resume, sizeof(recipe.resume));
    layout.reduced(ctx, base);
    if constexpr (Defer) {
        const auto indices = continuation->indices;
        if (pending->packet_.FinalizeBytes({base + indices.address, indices.bytes})) {
            publication->Publish(std::move(pending));
        } else {
            // The original tail ran. Restore its omitted stores; it cannot run twice.
            if (!pending->Materialize(backing))
                throw std::logic_error("Indexed packer continuation lost its output allocation");
        }
    }
    return true;
}
} // namespace indexed_packer_detail

inline bool TryRunCanonicalIndexedPacker(
    X86Context& ctx, const IndexedCanonicalPackerLayout& layout,
    const IndexedBankBinding& acquired, const mem::PhysicalAllocationOwner& owner,
    GuestWriteQuiescence& guest, HostWriteExclusion& host) {
    return indexed_packer_detail::CanonicalPacker<false>::Run(ctx, layout, acquired, owner, guest, host);
}

// Both domains must observe this publication. Same-thread source accesses
// must resolve it at their original boundaries. A host reader outside guest
// execution must hold admission through the same host gate for its whole read.
// Success completes the guest resume effects, even when sealing forces CPU stores.
inline bool TryRunDeferredIndexedPacker(
    X86Context& ctx, const IndexedCanonicalPackerLayout& layout,
    const IndexedBankBinding& acquired, const mem::PhysicalAllocationOwner& owner,
    GuestWriteQuiescence& guest, HostWriteExclusion& host, uint32_t packet_limit,
    IndexedDeferredPublication& publication) {
    return indexed_packer_detail::CanonicalPacker<true>::Run(
        ctx, layout, acquired, owner, guest, host, packet_limit, &publication);
}

} // namespace temp_recomp
