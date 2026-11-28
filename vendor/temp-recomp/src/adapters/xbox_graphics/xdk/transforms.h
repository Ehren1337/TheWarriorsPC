#pragma once
#include <cstdint>
#include "gpu/transforms.h"

namespace xdk {
// Xbox D3DTRANSFORMSTATETYPE: view=0, projection=1, texture=2..5,
// world=6..9. Invalid types have no native destination.
inline const gpu::Matrix4* NativeTransform(const gpu::TransformState& bank, uint32_t type) {
    if (type == 0) return &bank.view;
    if (type == 1) return &bank.projection;
    if (type < 6) return &bank.texture[type - 2];
    if (type < 10) return &bank.world[type - 6];
    return nullptr;
}
}  // namespace xdk
