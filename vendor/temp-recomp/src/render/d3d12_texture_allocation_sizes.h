#pragma once

#include "d3d12_texture_allocation_pair.h"
#include <array>
#include <cstdint>

namespace temp_recomp {

// Single-device, serialized cache of size queries for ordinary sampled 2D
// textures and small arrays. Actual placement and allocation remain the driver's responsibility.
class D3D12TextureAllocationSizes {
    struct Entry {
        uint64_t key = 0;
        D3D12_RESOURCE_ALLOCATION_INFO info{};
    };
    // Two adjacent entries retain colliding shapes without increasing capacity.
    using Bucket = std::array<Entry, 2>;
    std::array<Bucket, 32> entries_{};

    static uint64_t Key(const D3D12_RESOURCE_DESC& desc) noexcept {
        constexpr uint32_t max_dimension = 1u << 14;
        const auto format = uint32_t(desc.Format);
        if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            !desc.Width || desc.Width > max_dimension || !desc.Height || desc.Height > max_dimension ||
            !desc.DepthOrArraySize || desc.DepthOrArraySize > 16 || !desc.MipLevels || desc.MipLevels > 15 ||
            desc.SampleDesc.Count != 1 || desc.SampleDesc.Quality || desc.Layout != D3D12_TEXTURE_LAYOUT_UNKNOWN ||
            (desc.Alignment && desc.Alignment != D3D12_SMALL_RESOURCE_PLACEMENT_ALIGNMENT) ||
            (desc.Flags != D3D12_RESOURCE_FLAG_NONE && desc.Flags != D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ||
            !format || format > 255)
            return 0;
        return (desc.Width - 1) | (uint64_t(desc.Height - 1) << 14) | (uint64_t(desc.MipLevels) << 28) |
               (uint64_t(format) << 32) | (uint64_t(desc.Alignment != 0) << 40) |
               (uint64_t(desc.Flags == D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) << 41) |
               (uint64_t(desc.DepthOrArraySize - 1) << 42);
    }

    Bucket& Slot(uint64_t key) noexcept {
        const auto mixed = key ^ (key >> 17) ^ (key >> 36);
        return entries_[(mixed * 0x9e3779b185ebca87ull) >> 59];
    }

    const Entry* Find(uint64_t key) noexcept {
        if (!key) return nullptr;
        const auto& bucket = Slot(key);
        if (bucket[0].key == key) return &bucket[0];
        if (bucket[1].key == key) return &bucket[1];
        return nullptr;
    }

    void Remember(uint64_t key, D3D12_RESOURCE_ALLOCATION_INFO info) noexcept {
        if (!key || !info.SizeInBytes || info.SizeInBytes == UINT64_MAX || !info.Alignment)
            return;
        auto& bucket = Slot(key);
        if (bucket[0].key != key) bucket[1] = bucket[0];
        bucket[0] = {key, info};
    }

public:
    void Reset() noexcept { entries_ = {}; }

    D3D12_RESOURCE_ALLOCATION_INFO Query(ID3D12Device& device, const D3D12_RESOURCE_DESC& desc) {
        const auto key = Key(desc);
        if (!key) return device.GetResourceAllocationInfo(0, 1, &desc);
        if (const auto* hit = Find(key)) return hit->info;
        const auto info = device.GetResourceAllocationInfo(0, 1, &desc);
        Remember(key, info);
        return info;
    }

    std::array<D3D12_RESOURCE_ALLOCATION_INFO, 2> QueryPair(
        ID3D12Device& device, ID3D12Device4* batched,
        const D3D12_RESOURCE_DESC& first, const D3D12_RESOURCE_DESC& second) {
        const auto first_key = Key(first), second_key = Key(second);
        if (!batched || Find(first_key) || Find(second_key))
            return {Query(device, first), Query(device, second)};
        const auto info = QueryD3D12TextureAllocationPair(device, batched, first, second);
        Remember(first_key, info[0]);
        Remember(second_key, info[1]);
        return info;
    }
};

} // namespace temp_recomp
