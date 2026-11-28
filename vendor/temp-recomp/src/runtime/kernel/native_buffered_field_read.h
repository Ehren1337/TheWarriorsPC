#pragma once

#include "../buffered_field_group.h"
#include "../core/log.h"
#include "../guest_backing_lease.h"
#include "../guest_dispatch.h"

#include <atomic>
#include <cstdlib>

namespace kernel {

inline bool NativeBufferedFieldGroupEnabled() noexcept {
    const auto* setting = std::getenv("TEMP_RECOMP_NATIVE_BUFFERED_FIELD_GROUP");
    return !setting || (setting[0] == '1' && setting[1] == '\0');
}

inline constinit std::atomic<bool> native_buffered_field_group_reported{false};

[[gnu::cold, gnu::noinline]] inline void ReportNativeBufferedFields() {
    if (!native_buffered_field_group_reported.exchange(true, std::memory_order_relaxed))
        LOGR("native buffered field read: grouped six resident words");
}

[[gnu::always_inline]] inline bool TryReadNativeBufferedFields(
    X86Context& ctx, uint8_t* base, const temp_recomp::buffered_field_group::Recipe& recipe) {
    namespace fields = temp_recomp::buffered_field_group;
    const auto stack = GetOwnedGuestStack(ctx, base);
    if (!stack || ctx.df) return false;
    {
        const mem::BackingLease lease;
        if (!fields::TryRead(ctx, base, stack, recipe, [&](fields::Range range) {
            return lease.Contains(range.address, range.size);
        })) return false;
    }
    if (!native_buffered_field_group_reported.load(std::memory_order_relaxed)) [[unlikely]]
        ReportNativeBufferedFields();
    return true;
}

}  // namespace kernel
