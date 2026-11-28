#pragma once

#include <d3d12.h>
#include <array>

namespace temp_recomp {

inline std::array<D3D12_RESOURCE_ALLOCATION_INFO, 2> QueryD3D12TextureAllocationPair(
    ID3D12Device& device, ID3D12Device4* batched,
    const D3D12_RESOURCE_DESC& first, const D3D12_RESOURCE_DESC& second) {
    if (batched) {
        const D3D12_RESOURCE_DESC descriptions[]{first, second};
        D3D12_RESOURCE_ALLOCATION_INFO1 individual[2]{};
        const auto total = batched->GetResourceAllocationInfo1(0, 2, descriptions, individual);
        // Use the individual sizes. The combined size can include padding.
        const auto valid = [](const auto& info) {
            return info.SizeInBytes && info.SizeInBytes != UINT64_MAX && info.Alignment;
        };
        if (total.SizeInBytes != UINT64_MAX && valid(individual[0]) && valid(individual[1]))
            return {{{individual[0].SizeInBytes, individual[0].Alignment},
                     {individual[1].SizeInBytes, individual[1].Alignment}}};
    }
    return {device.GetResourceAllocationInfo(0, 1, &first),
            device.GetResourceAllocationInfo(0, 1, &second)};
}

} // namespace temp_recomp
