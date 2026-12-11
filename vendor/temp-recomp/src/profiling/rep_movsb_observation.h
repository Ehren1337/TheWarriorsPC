// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
#pragma once

#include "../runtime/cpu/x86_ops.h"
#include "native_trace.h"

namespace temp_recomp {

inline void ObserveRepMovsb(X86Context& ctx, uint8_t* base, uint32_t site) {
    const uint32_t count = ctx.ecx;
    const uint32_t distance = ctx.edi - ctx.esi;
    const bool forward = !ctx.df && count && uint64_t((std::max)(ctx.esi, ctx.edi)) + count <= (uint64_t(1) << 32);
    const bool overlap = forward && ctx.edi > ctx.esi && distance < count;
    bool sample = false;
    if (forward && TracyIsConnected) {
        // Retain all large requests and an unbiased subset of small ones.
        static thread_local uint32_t state = 0x72e31a6b;
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        sample = count >= 128 || (state & 15) == 0;
    }
    ZoneNamedN(copy, "Guest forward REP MOVSB", sample);
    if (copy.IsActive()) {
        char text[12];
        const auto end = std::to_chars(text, text + sizeof(text), site).ptr;
        ZoneTextV(copy, text, size_t(end - text));
        ZoneValueV(copy, (uint64_t(count) << 32) | (overlap ? distance : 0));
    }
    x86_rep_movs(ctx, base, 1);
}

} // namespace temp_recomp
