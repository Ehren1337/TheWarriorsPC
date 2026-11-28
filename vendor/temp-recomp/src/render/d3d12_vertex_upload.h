// Plan native typed vertex views without allocating or touching GPU memory.
#pragma once

#include <d3d12.h>
#include <cstdint>
#include <span>

namespace temp_recomp {
struct D3D12VertexUploadPlan {
    uint64_t end = 0;
    uint64_t bytes = 0;
};

// The caller supplies stack scratch for views. Only a successful return
// publishes the cursor and permits the caller to copy the planned streams.
template<class Stream, class PackedWidth>
bool PlanD3D12PrimaryVertexStreams(std::span<const Stream> streams, uint64_t used, uint64_t capacity,
                                   D3D12_GPU_VIRTUAL_ADDRESS gpu, D3D12_VERTEX_BUFFER_VIEW* views,
                                   D3D12VertexUploadPlan& output, const PackedWidth& packed_width) noexcept {
    constexpr uint64_t padding = 15;
    if (used > capacity || capacity > UINT64_MAX - padding || gpu > UINT64_MAX - capacity) return false;

    D3D12VertexUploadPlan plan{used, 0};
    for (size_t slot = 0; slot < streams.size(); ++slot) {
        const auto& stream = streams[slot];
        const auto start = (plan.end + padding) & ~padding;
        const auto [stride, bytes] = packed_width(slot, stream);
        if (!stream.src || !bytes || start > capacity || bytes > capacity - start) return false;
        views[slot] = {gpu + start, bytes, stride};
        plan.end = start + bytes;
        plan.bytes += bytes;
    }
    output = plan;
    return true;
}
} // namespace temp_recomp
