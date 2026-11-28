#pragma once

#include "../core/log.h"
#include "../guest_backing_lease.h"
#include "../guest_memory_layout.h"
#include "../guest_stack_access.h"
#include "../ieee_crc32.h"

#include <cstdlib>
#include <windows.h>

namespace kernel {
namespace crc32_detail {

inline bool ReadableRange(const uint8_t* data, uint32_t size) noexcept {
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(data, &info, sizeof info) != sizeof info || info.State != MEM_COMMIT ||
        (info.Protect & PAGE_GUARD)) return false;
    switch (info.Protect & 0xff) {
        case PAGE_READONLY:
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return size <= info.RegionSize - (reinterpret_cast<uintptr_t>(data) -
                                             reinterpret_cast<uintptr_t>(info.BaseAddress));
        default:
            return false;
    }
}

}  // namespace crc32_detail

inline bool NativeCrc32Enabled() noexcept {
    const char* value = std::getenv("TEMP_RECOMP_NATIVE_CRC32");
    return !value || value[0] != '0' || value[1] != '\0';
}

// Generated after the CPU operations header. Refusal leaves the guest frame
// intact for the original function, including its access order on bad spans.
inline bool TryNativeCrc32(X86Context& ctx, uint8_t* base, uint32_t table) {
    const auto stack = GetOwnedGuestStack(ctx, base);
    const uint32_t sp = ctx.esp;
    if (!stack || stack.low < mem::kStackBase || sp < stack.low || sp - stack.low < 12 ||
        uint64_t(sp) + 16 > stack.high)
        return false;

    const uint32_t input = X86_MEM32(sp + 8);
    const uint32_t bytes = X86_MEM32(sp + 12);
    // Small buffers stay on the original loop. The larger path validates
    // both ranges and keeps their user-space backing pinned until it returns.
    if (bytes < 4096 || input < mem::kUserLow || uint64_t(input) + bytes > mem::kUserHigh ||
        table < mem::kUserLow || uint64_t(table) + 1024 > mem::kUserHigh) return false;

    const mem::BackingLease lease;
    if (lease.MappingToken().base != base || !lease.Contains(sp - 12, 28) || !lease.Contains(input, bytes) ||
        !lease.Contains(table, 1024) || !crc32_detail::ReadableRange(base + input, bytes) ||
        !crc32_detail::ReadableRange(base + table, 1024) ||
        std::memcmp(base + table, temp_recomp::IeeeCrcTables[0].data(), 1024) != 0) return false;

    X86_MEM32(sp - 4) = ctx.ebp;
    X86_MEM32(sp - 8) = ctx.esi;
    uint32_t remainder = ~X86_MEM32(sp + 4);
    X86_MEM32(sp - 12) = ctx.edi;

    const auto* data = base + input;
    const uint32_t last_block_byte = (bytes & ~7u) - 1;
    remainder = temp_recomp::IeeeCrc32Update(remainder, {data, last_block_byte});
    // The final short loop leaves EDX at the last table index of the
    // eight-byte loop. Preserve it even when the caller ends in a tail.
    const uint8_t final_block_byte = data[last_block_byte];
    const uint32_t index = static_cast<uint8_t>(remainder ^ final_block_byte);
    remainder = temp_recomp::IeeeCrcByte(remainder, final_block_byte);
    remainder = temp_recomp::IeeeCrc32Update(remainder, {data + last_block_byte + 1, bytes % 8});

    ctx.edi = X86_MEM32(sp - 12);
    ctx.eax = ~remainder;
    ctx.esi = X86_MEM32(sp - 8);
    ctx.ebp = X86_MEM32(sp - 4);
    ctx.esp = sp + 4;
    ctx.ecx = input + bytes;
    ctx.edx = index;
    [[maybe_unused]] static const bool reported = [] {
        LOGR("native CRC32: verified guest buffer and checksum table");
        return true;
    }();
    return true;
}

}  // namespace kernel
