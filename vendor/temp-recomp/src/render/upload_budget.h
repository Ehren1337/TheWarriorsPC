#pragma once
#include "d3d12_upload.h"
#include <algorithm>
#include <cstring>

namespace temp_recomp {
struct UploadArenaBudget {
    uint64_t initial = 16ull << 20;
    uint64_t maximum = 64ull << 20;
    bool adaptive = true;
};

inline bool ParseUploadArenaBudget(const char* value, UploadArenaBudget& output) noexcept {
    UploadArenaBudget next;
    if (value && *value && std::strcmp(value, "auto") != 0) {
        uint64_t fixed = 0;
        if (std::strcmp(value, "16") == 0) fixed = 16ull << 20;
        else if (std::strcmp(value, "32") == 0) fixed = 32ull << 20;
        else if (std::strcmp(value, "64") == 0) fixed = 64ull << 20;
        else return false;
        next = {fixed, fixed, false};
    }
    output = next;
    return true;
}

// Fixed32/64 retain the old8MiB reserve. Small arenas keep one quarter free.
inline uint64_t UploadArenaReserve(uint64_t capacity) noexcept {
    return std::min(8ull << 20, capacity / 4);
}
inline uint64_t UploadArenaGrowth(const UploadArenaBudget& policy,
    uint64_t capacity, uint64_t required) noexcept {
    if (!capacity || !policy.adaptive || capacity >= policy.maximum || required <= capacity) return capacity;
    uint64_t next = capacity;
    do {
        next = next > policy.maximum / 2 ? policy.maximum : next * 2;
    } while (next < required && next < policy.maximum);
    return next;
}

// The two ordinary owners provide a capacity floor. A lone oversized
// owner is evidence of demand only if its submitted usage exceeded that
// floor. Keep the original upper bound and the established spill path.
inline uint64_t FirstUseUploadArenaCapacity(const UploadArenaBudget& policy,
    uint64_t largest, uint64_t second, uint64_t first, uint64_t recent_use, bool spilled) noexcept {
    if (!policy.adaptive || !first || spilled || recent_use > second) return largest;
    return std::min(largest, UploadArenaGrowth(policy, second, first));
}

// Ordinary native adaptive streams start smaller but keep the original maximum,
// spill allocation and completed-owner growth. Fixed budgets/extensions/history
// retain their original policy. Invalid configuration publishes no changes.
inline bool ConfigureDemandUploadBudget(UploadArenaBudget& policy,const char* value,
    bool eligible,bool& enabled)noexcept {
    if(value&&std::strcmp(value,"0")&&std::strcmp(value,"1"))return false;
    constexpr uint64_t alignment=D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    if(!policy.initial||policy.maximum<policy.initial||
       policy.initial%alignment||policy.maximum%alignment)return false;
    const bool next=eligible&&policy.adaptive&&(!value||!std::strcmp(value,"1"));
    if(next)policy.initial=std::min(policy.initial,8ull<<20);
    enabled=next;return true;
}

// A successful spill belongs to the current draw and keeps its real GPU owner.
// Only the NEXT draw drains/grows through the caller's existing full submission
// and actual fence wait. Never submit,reset,wrap or discard mid-draw uploads.
inline bool UploadArenaNeedsDrain(bool demand,bool spilled,uint64_t used,uint64_t capacity)noexcept {
    return demand?spilled:used>capacity-UploadArenaReserve(capacity);
}

// Caller must have reset the command list and discarded all CPU-side slices.
// Actual fence completion is checked again before releasing the old resource.
// This function never waits. Failed creation/mapping keeps the old arena usable.
template<class Ops = D3D12UploadOps>
HRESULT GrowD3D12UploadArena(ID3D12Device* device, ID3D12Fence* fence,
    uint64_t submitted_fence, bool fresh_command_list,
    Microsoft::WRL::ComPtr<ID3D12Resource>& arena, uint8_t*& mapped,
    uint64_t& capacity, uint64_t used, uint64_t desired, const Ops& ops = {}) {
    if (!device || !fence || !arena || !mapped || !fresh_command_list || used ||
        !capacity || desired <= capacity || desired % D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT ||
        arena->GetDesc().Width != capacity) return E_INVALIDARG;
    const uint64_t completed = fence->GetCompletedValue();
    if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
    if (completed < submitted_fence) return E_PENDING;
    Microsoft::WRL::ComPtr<ID3D12Resource> next;
    uint8_t* cpu = nullptr;
    HRESULT hr = CreateD3D12UploadBuffer(device, desired, next, cpu, ops);
    if (FAILED(hr)) return hr;
    arena = std::move(next);
    mapped = cpu;
    capacity = desired;
    return S_OK;
}
} // namespace temp_recomp
