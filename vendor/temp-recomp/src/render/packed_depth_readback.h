#pragma once

#include "target_snapshot.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace temp_recomp {

// Owns a mapped readback until the guest store finishes. A zero native pitch
// denotes a mapping already packed for the Xbox. Exact snapshots serve the
// fallback for formats with separate depth and stencil planes.
struct GuestDepthReadback {
    std::shared_ptr<const uint8_t> data;
    size_t size = 0;
    std::shared_ptr<const TargetSnapshot> exact;
    TargetSnapshotDescription native{};
    uint32_t native_pitch = 0;

    std::span<const uint8_t> Bytes() const { return {data.get(), size}; }
};

} // namespace temp_recomp
