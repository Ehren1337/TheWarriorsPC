// SPDX-License-Identifier: LicenseRef-temp-recomp-No-Sale-1.0
// The lighting switch and skin mode as the older library last flushed them into the command stream.
#pragma once
#include "../../render/lighting.h"
#include <cstdint>
#include <optional>

namespace xdk {
// Titles write D3DRS_LIGHTING straight into the older library's CPU table. The
// library sends it with the next primitive that needs it, so a primitive already
// pushed must not see a later change: lit geometry turns unlit, or flat artwork
// without normals turns dark, from whichever draw the consumer had reached
// (Fuzion Frenzy's demo). NV097_SET_LIGHTING_ENABLE is what the hardware
// draws with. Lights, materials and transforms come from API calls that drain
// the stream first. Only the native snapshot changes; the title's table stays.
// D3DRS_VERTEXBLEND goes out as NV097_SET_SKIN_MODE with the same numbers; the
// hardware starts with skinning off, so a draw before any mode was sent has none.
class InlineLightingState {
    std::optional<bool> enabled_;
    uint32_t skin_ = 0;

public:
    void Reset() { enabled_.reset(); skin_ = 0; }
    static bool Method(uint32_t method) { return method == 0x314 || method == 0x328; }
    void Write(uint32_t method, uint32_t value) {
        if (method == 0x328) skin_ = value;
        else enabled_ = value != 0;
    }
    gpu::FixedVertexControls Apply(gpu::FixedVertexControls controls) const {
        if (enabled_) controls.lighting = *enabled_;
        controls.vertex_blend = skin_;
        return controls;
    }
};
} // namespace xdk
