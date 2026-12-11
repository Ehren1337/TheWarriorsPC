#pragma once

#include "../buffered_field_group.h"
#include "../core/log.h"
#include "../guest_backing_lease.h"
#include "../guest_dispatch.h"

#include <atomic>
#include <cstdlib>

namespace kernel {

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
        const bool default_protection = lease.PrivatePagesHaveDefaultProtection();
        const auto can_read = [&](fields::Range range) {
            // The restricted check already verifies commitment under this lease.
            return default_protection ? lease.Contains(range.address, range.size)
                                      : lease.AllowsCommittedPrivate(range.address, range.size, false);
        };
        const auto permitted = [&](fields::Range range, bool write) {
            return default_protection || lease.AllowsCommittedPrivate(range.address, range.size, write);
        };
        if (!fields::TryRead(ctx, base, stack, recipe, can_read, permitted)) return false;
    }
    if (!native_buffered_field_group_reported.load(std::memory_order_relaxed)) [[unlikely]]
        ReportNativeBufferedFields();
    return true;
}

}  // namespace kernel
