// Adapted from the project's XboxXBERecomp boot and thread adapters. See vendor/licenses/XboxXBERecomp/LICENSE.
#pragma once

#include <algorithm>
#include <cstdint>
#include <optional>

namespace temp_recomp {

struct GuestThreadStack {
    uint32_t stack_bytes;
    uint32_t tls_bytes;
    uint32_t allocation_bytes;
};

constexpr std::optional<GuestThreadStack> PlanGuestThreadStack(uint32_t stack, uint64_t tls) {
    if (tls > UINT32_MAX) return std::nullopt;
    stack = std::max(stack, uint32_t{0x10000});
    const uint64_t aligned_tls = (tls + 3) & ~uint64_t{3};
    const uint64_t bytes = uint64_t(stack) + aligned_tls + 0x1000;
    // The backing allocator rounds its commit to the next 64 KiB boundary.
    if (bytes > UINT32_MAX - 0xffffu) return std::nullopt;
    return GuestThreadStack{stack, static_cast<uint32_t>(aligned_tls), static_cast<uint32_t>(bytes)};
}

struct XbeThreadLocalStorage {
    uint32_t data_start;
    uint32_t data_end;
    uint32_t zero_fill;
};

constexpr std::optional<GuestThreadStack> PlanXbeEntryThread(uint32_t stack,
                                                            std::optional<XbeThreadLocalStorage> tls) {
    if (!tls) return PlanGuestThreadStack(stack, 0);
    if (tls->data_end < tls->data_start) return std::nullopt;
    const uint64_t initialized = tls->data_end - tls->data_start;
    const uint64_t aligned = (initialized + tls->zero_fill + 15) & ~uint64_t{15};
    return PlanGuestThreadStack(stack, aligned + 4);
}

} // namespace temp_recomp
