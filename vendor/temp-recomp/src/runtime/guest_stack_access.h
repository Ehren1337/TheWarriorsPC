#pragma once

#include <cstdint>

struct X86Context;

namespace kernel {

struct GuestStackRange {
    uint32_t low;
    uint32_t high;

    explicit operator bool() const noexcept { return low < high; }
};

// The current thread keeps this stack committed throughout its guest call.
// Verify the context, thread identity and memory mapping before using the range.
GuestStackRange GetOwnedGuestStack(const X86Context& ctx, const uint8_t* base) noexcept;

}  // namespace kernel
