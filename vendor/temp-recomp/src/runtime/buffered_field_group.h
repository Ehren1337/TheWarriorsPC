#pragma once

#include "guest_stack_access.h"
#include "guest_memory_layout.h"
#include "x86_guest_context.h"

#include <array>
#include <bit>
#include <cstring>
#include <limits>

namespace temp_recomp::buffered_field_group {

struct Range {
    uint32_t address, size;
    uint64_t end() const noexcept { return uint64_t(address) + size; }
    bool overlaps(Range other) const noexcept {
        return address < other.end() && other.address < end();
    }
    bool linear() const noexcept {
        return address && end() <= (uint64_t(1) << 32) &&
               !overlaps({mem::kContiguousBase, mem::kPhysicalSize}) &&
               !overlaps({mem::kWriteCombineBase, mem::kPhysicalSize});
    }
};

template<class T>
T Load(const uint8_t* base, uint32_t address) noexcept {
    T value;
    std::memcpy(&value, base + address, sizeof(value));
    return value;
}

inline void Store(uint8_t* base, uint32_t address, uint32_t value) noexcept {
    std::memcpy(base + address, &value, sizeof(value));
}

// These operands come from the proved caller and wrapper shapes. The memory
// guard must hold its admission while the call reads and publishes the group.
struct Recipe {
    uint32_t reader, inner_return, narrow_return, wide_return;
};

template<class ReadCheck, class AccessCheck>
inline bool TryRead(X86Context& ctx, uint8_t* base, kernel::GuestStackRange stack,
                    const Recipe& recipe, const ReadCheck& can_read, const AccessCheck& permitted) {
    static_assert(std::endian::native == std::endian::little);
    constexpr uint32_t scratch = 36, frame_bytes = 0xd4;
    constexpr uint32_t values_bytes = 6 * sizeof(uint16_t);
    const uint32_t sp = ctx.esp;
    if (!base || !stack || !recipe.reader || ctx.df ||
        uint64_t(stack.low) + scratch > sp || uint64_t(sp) + frame_bytes > stack.high)
        return false;
    const Range frame{sp - scratch, scratch + frame_bytes};
    const Range owner{ctx.ebp, 16};
    const auto readable = [&](Range range) {
        return range.linear() && !frame.overlaps(range) && can_read(range);
    };
    if (!frame.linear() || !permitted(Range{sp + 0xd0, 4}, false) || !readable(owner)) return false;

    const bool narrow_slot = Load<int32_t>(base, sp + 0xd0) <= 10;
    const Range vtable{Load<uint32_t>(base, owner.address), 12};
    if (!readable(vtable) ||
        Load<uint32_t>(base, vtable.address + (narrow_slot ? 8 : 4)) != recipe.reader)
        return false;

    const Range stream{Load<uint32_t>(base, owner.address + 12), 24};
    if (owner.overlaps(stream) || vtable.overlaps(stream) || !readable(stream))
        return false;
    const uint32_t buffer = Load<uint32_t>(base, stream.address + 8);
    const uint32_t cursor = Load<uint32_t>(base, stream.address + 16);
    const uint32_t end = Load<uint32_t>(base, stream.address + 20);
    if (end < cursor || end - cursor < values_bytes || end - cursor > INT32_MAX ||
        uint64_t(buffer) + cursor + values_bytes > (uint64_t(1) << 32))
        return false;
    const Range bytes{buffer + cursor, values_bytes};
    if (stream.overlaps(bytes) || !readable(bytes)) return false;
    // Prove the stores before changing any words. The version and other
    // stream fields only need read access, even across a page boundary.
    if (!permitted(Range{sp - scratch, scratch}, true) || !permitted(Range{sp + 0x14, 0x50}, true) ||
        !permitted(Range{stream.address + 16, 4}, true)) return false;

    std::array<uint16_t, 6> values;
    std::memcpy(values.data(), base + bytes.address, sizeof(values));
    constexpr uint32_t slots[]{0x2c, 0x14, 0x50, 0x60, 0x58};
    for (size_t i = 0; i < std::size(slots); ++i) Store(base, sp + slots[i], values[i]);
    Store(base, stream.address + 16, cursor + values_bytes);

    // Each resident read writes the same transient stack addresses. Publish the
    // final read's return words and saved registers as the original does.
    const uint32_t ecx = (owner.address & 0xffff0000u) | values.back();
    Store(base, sp - 4, narrow_slot ? recipe.narrow_return : recipe.wide_return);
    Store(base, sp - 8, ecx);
    Store(base, sp - 12, ctx.ebx);
    Store(base, sp - 16, 0);
    Store(base, sp - 20, sp - 8);
    Store(base, sp - 24, recipe.inner_return);
    Store(base, sp - 28, ctx.ebp);
    Store(base, sp - 32, ctx.esi);
    Store(base, sp - 36, values[1]);
    ctx.eax = values.back();
    ctx.ecx = ecx;
    ctx.edx = sizeof(uint16_t);
    ctx.edi = values[1];
    ctx.last_icall = recipe.reader;
    return true;
}

}  // namespace temp_recomp::buffered_field_group
