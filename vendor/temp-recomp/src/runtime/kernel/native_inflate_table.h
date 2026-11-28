#pragma once

#if defined(_WIN32) && TEMP_RECOMP_GUEST_EXECUTION_TRACKING && TEMP_RECOMP_NATIVE_INFLATE_TABLES

#include "../captured_physical_write.h"
#include "../guest_memory_layout.h"
#include "../guest_stack_access.h"
#include "../guest_write_quiescence.h"
#include "cpu/x86_ops.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

namespace temp_recomp::inflate_table_detail {

// The adapter checks operand widths, range ownership and alias overlap before
// building. These spans cover every store in the recognized whole routine.
struct Span {
    uint32_t start, bytes;
    bool write;
    uint64_t End() const noexcept { return uint64_t(start) + bytes; }
};

// The caller proves the frame and argument spans are backed, aligned and
// disjoint from each other (including both physical aliases).
inline bool BuildInflateTableCall(X86Context &ctx, uint8_t *base) noexcept {
    const uint32_t f = ctx.esp - 0x10c;
    const uint32_t count = X86_MEM32(f + 0x110);
    const uint32_t simple = X86_MEM32(f + 0x114);
    const uint32_t lengths = ctx.ecx;
    const uint32_t width_out = ctx.eax;
    const uint32_t bases = X86_MEM32(f + 0x118);
    const uint32_t extras = X86_MEM32(f + 0x11c);
    const uint32_t root_out = X86_MEM32(f + 0x120);
    const uint32_t tables = X86_MEM32(f + 0x124);
    const uint32_t used_out = X86_MEM32(f + 0x128);
    const uint32_t work = X86_MEM32(f + 0x12c);
    constexpr uint32_t max_bits = 15;
    constexpr uint32_t capacity = 1440;
    if (!count || count > 288 || simple > count || X86_MEM32(used_out) > capacity)
        return false;

    std::array<uint32_t, max_bits + 1> counts{};
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t width = X86_MEM32(lengths + 4 * i);
        if (width > max_bits)
            return false;
        ++counts[width];
    }
    const bool empty = counts[0] == count;
    unsigned first = 0, last = 0;
    if (!empty) {
        first = 1;
        while (!counts[first])
            ++first;
        last = max_bits;
        while (!counts[last])
            --last;
        uint32_t remaining = 1u << first;
        for (unsigned bits = first; bits <= last; ++bits) {
            if (remaining < counts[bits])
                return false;
            remaining = (remaining - counts[bits]) * 2;
        }
        if (remaining)
            return false;
    }

    X86_MEM32(f) = ctx.edi;
    X86_MEM32(f + 4) = ctx.esi;
    X86_MEM32(f + 8) = ctx.ebp;
    X86_MEM32(f + 12) = ctx.ebx;
    std::memcpy(base + f + 0x50, counts.data(), sizeof(counts));

    if (empty) {
        X86_MEM32(root_out) = 0;
        X86_MEM32(width_out) = 0;
        ctx.eax = 0;
        ctx.ecx = f + 0x50;
        ctx.edx = 0;
        ctx.esp += 4;
        return true;
    }

    const uint32_t padding = X86_MEM32(f + 0x34) & 0xffff0000;
    const unsigned root = std::clamp(uint32_t(X86_MEM32(width_out)), first, last);
    X86_MEM32(width_out) = root;
    X86_MEM32(f + 0x10) = root;
    X86_MEM32(f + 0x14) = first;
    X86_MEM32(f + 0x28) = last;
    X86_MEM32(f + 0x4c) = 0;
    X86_MEM32(f + 0x94) = 0;
    uint32_t offsets = 0;
    for (unsigned width = 1; width < last; ++width) {
        offsets += counts[width];
        X86_MEM32(f + 0x94 + 4 * width) = offsets;
    }
    for (uint32_t i = 0; i < count; ++i) {
        if (const auto width = X86_MEM32(lengths + 4 * i)) {
            const auto at = f + 0x90 + 4 * width;
            const uint32_t slot = X86_MEM32(at);
            X86_MEM32(work + 4 * slot) = i;
            X86_MEM32(at) = slot + 1;
        }
    }
    X86_MEM32(f + 0x110) = count - counts[0];
    X86_MEM32(f + 0x20) = work;
    X86_MEM32(f + 0x2c) = 0;
    X86_MEM32(f + 0x90) = 0;
    X86_MEM32(f + 0x18) = uint32_t(-1);
    X86_MEM32(f + 0xd0) = 0;
    X86_MEM32(f + 0x30) = 0;
    X86_MEM32(f + 0x40) = first - 1;
    X86_MEM32(f + 0x24) = f + 0x50 + 4 * first;

    int level = -1;
    int consumed = -int(root);
    uint32_t code = 0;
    uint32_t slots = 0;
    uint32_t page = 0;
    uint32_t next_symbol = work;
    uint32_t used = X86_MEM32(used_out);
    for (unsigned width = first; width <= last; ++width) {
        X86_MEM32(f + 0x1c) = counts[width];
        for (uint32_t remaining = counts[width]; remaining; --remaining) {
            X86_MEM32(f + 0x1c) = remaining - 1;
            while (int(width) > consumed + int(root)) {
                ++level;
                X86_MEM32(f + 0x18) = uint32_t(level);
                X86_MEM32(f + 0x44) = uint32_t(consumed);
                consumed += int(root);
                X86_MEM32(f + 0x3c) = consumed + root;
                const unsigned limit = std::min(last - consumed, root);
                unsigned bits = width - consumed;
                uint32_t needed = 1u << bits;
                if (needed > remaining && bits < limit) {
                    needed -= remaining;
                    unsigned next_width = width;
                    while (++bits < limit) {
                        needed *= 2;
                        const uint32_t available = counts[++next_width];
                        if (needed <= available)
                            break;
                        needed -= available;
                    }
                }
                slots = 1u << bits;
                if (slots > capacity - used) {
                    ctx.eax = uint32_t(-4);
                    ctx.ecx = bits;
                    ctx.edx = used + slots;
                    ctx.esp += 4;
                    return true;
                }
                const auto owner = f + 0xd0 + 4 * level;
                page = tables + 8 * used;
                X86_MEM32(f + 0x48) = owner;
                X86_MEM32(owner) = page;
                used += slots;
                X86_MEM32(used_out) = used;
                X86_MEM32(f + 0x30) = page;
                if (!level) {
                    X86_MEM32(root_out) = page;
                } else {
                    X86_MEM32(f + 0x90 + 4 * level) = code;
                    const uint32_t parent = X86_MEM32(owner - 4);
                    const uint32_t index = code >> (consumed - int(root));
                    const uint32_t packed = padding | root << 8 | bits;
                    X86_MEM32(f + 0x34) = packed;
                    X86_MEM32(parent + 8 * index) = packed;
                    X86_MEM32(parent + 8 * index + 4) = (page - parent) / 8 - index;
                }
            }

            const uint32_t symbol = X86_MEM32(next_symbol);
            next_symbol += 4;
            X86_MEM32(f + 0x20) = next_symbol;
            const uint32_t operation = symbol < simple
                                           ? (symbol >= 256 ? 96 : 0)
                                           : uint8_t(80 + X86_MEM8(extras + 4 * (symbol - simple)));
            const uint32_t value = symbol < simple ? symbol : X86_MEM32(bases + 4 * (symbol - simple));
            const uint32_t bits = width - consumed;
            const uint32_t packed = padding | bits << 8 | operation;
            X86_MEM32(f + 0x34) = packed;
            for (uint32_t index = code >> consumed; index < slots; index += 1u << bits) {
                X86_MEM32(page + 8 * index) = packed;
                X86_MEM32(page + 8 * index + 4) = value;
            }

            uint32_t bit = 1u << (width - 1);
            for (; code & bit; bit >>= 1)
                code ^= bit;
            code ^= bit;
            X86_MEM32(f + 0x2c) = code;
            while ((code & ((1u << consumed) - 1)) != X86_MEM32(f + 0x90 + 4 * level)) {
                --level;
                consumed -= int(root);
            }
            X86_MEM32(f + 0x18) = uint32_t(level);
        }
        X86_MEM32(f + 0x24) = f + 0x50 + 4 * (width + 1);
        X86_MEM32(f + 0x40) = width;
        X86_MEM32(f + 0x14) = width + 1;
    }
    ctx.eax = 0;
    ctx.ecx = last + 1;
    ctx.edx = 0;
    ctx.esp += 4;
    return true;
}

// Take the same nonblocking execution and writer gates as other direct guest
// publications. Bound all physical stores by one owned allocation, while
// retaining the private memory lease for XBE data and the current stack.
inline bool TryBuildOnStack(X86Context &ctx, uint8_t *base, kernel::GuestStackRange stack) {
    const uint32_t entry = ctx.esp;
    if (!base || !stack || stack.low < mem::kStackBase || entry < stack.low || entry - stack.low < 0x10c ||
        uint64_t(entry) + 36 > stack.high || entry % 4)
        return false;
    auto *host = mem::ActiveHostWriteExclusion();
    if (!host || !host->IsBoundCovering(base, uint64_t(1) << 32))
        return false;
    const mem::BackingLease lease;
    const uint32_t frame = entry - 0x10c;
    if (lease.MappingToken().base != base)
        return false;
    const auto guest = NativeGuestExecutionDomain().TryCapture();
    if (!guest)
        return false;
    const auto writer = host->TryCapture();
    if (!writer)
        return false;

    if (!lease.AllowsManagedPrivate(frame, 0x130, true))
        return false;
    const uint32_t count = X86_MEM32(entry + 4), simple = X86_MEM32(entry + 8);
    if (!count || count > 288 || simple > count)
        return false;
    const uint32_t used_slot = X86_MEM32(entry + 28);
    const uint32_t tables = X86_MEM32(entry + 24);
    if (used_slot % 4 || used_slot < stack.low || uint64_t(used_slot) + 4 > stack.high ||
        !lease.AllowsManagedPrivate(used_slot, 4, true))
        return false;
    const uint32_t used = X86_MEM32(used_slot);
    if (used > 1440 || uint64_t(tables) + 1440 * 8 > UINT32_MAX)
        return false;

    std::array<mem::PhysicalWriteRange, 4> physical_writes;
    size_t physical_write_count = 0;
    const auto validate = [&](Span &span) {
        if (!span.bytes)
            return true;
        if (span.start % 4 || span.start < mem::kUserLow)
            return false;
        const auto end = span.End();
        if ((span.start >= stack.low && end <= stack.high) || (!span.write && end <= mem::kUserHigh))
            return lease.AllowsManagedPrivate(span.start, span.bytes, span.write);
        if (!lease.PhysicalMappingToken(span.start, span.bytes) ||
            !lease.ObservePhysicalAllocation(span.start, span.bytes))
            return false;
        if (span.start >= mem::kWriteCombineBase)
            span.start -= mem::kWriteCombineBase - mem::kContiguousBase;
        if (span.write) {
            if (physical_write_count == physical_writes.size())
                return false;
            physical_writes[physical_write_count++] = {span.start, span.bytes};
        }
        return true;
    };
    const uint32_t extra = 4 * (count - simple);
    std::array spans{Span{frame, 0x130, true},
                     Span{used_slot, 4, true},
                     Span{ctx.ecx, 4 * count, false},
                     Span{ctx.eax, 4, true},
                     Span{X86_MEM32(entry + 12), extra, false},
                     Span{X86_MEM32(entry + 16), extra, false},
                     Span{X86_MEM32(entry + 20), 4, true},
                     Span{tables + 8 * used, 8 * (1440 - used), true},
                     Span{X86_MEM32(entry + 32), 4 * count, true}};
    for (size_t i = 2; i < spans.size(); ++i)
        if (!validate(spans[i]))
            return false;
    if (!physical_write_count)
        return false;
    for (size_t i = 0; i < spans.size(); ++i) {
        const auto &a = spans[i];
        if (!a.bytes)
            continue;
        for (size_t j = 0; j < i; ++j) {
            const auto &b = spans[j];
            if (b.bytes && (a.write || b.write) && a.start < b.End() && b.start < a.End())
                return false;
        }
    }

    struct Publication {
        X86Context &ctx;
        uint8_t *base;
        bool handled = false;
        static void Run(void *context) noexcept {
            auto &call = *static_cast<Publication *>(context);
            call.handled = BuildInflateTableCall(call.ctx, call.base);
        }
    };
    Publication command{ctx, base};
    if (!mem::TryPublishObservedPhysical(lease, writer,
                                         std::span(physical_writes.data(), physical_write_count),
                                         Publication::Run, &command))
        return false;
    return command.handled;
}

} // namespace temp_recomp::inflate_table_detail

namespace kernel {

inline bool NativeInflateTablesEnabled() noexcept {
    const char *choice = std::getenv("TEMP_RECOMP_NATIVE_INFLATE_TABLES");
    return !choice || std::strcmp(choice, "0") != 0;
}

inline bool TryNativeInflateTable(X86Context &context, uint8_t *base) {
    return temp_recomp::inflate_table_detail::TryBuildOnStack(context, base,
                                                              GetOwnedGuestStack(context, base));
}

} // namespace kernel

#endif
