#pragma once
#include "d3d12_image_decode.h"
#include "packed_palette_decode.h"

#include <algorithm>
#include <dxgi1_4.h>

namespace temp_recomp {

// Filtered UNORM parity is currently qualified on this hardware adapter.
inline bool CompactPaletteFilteringQualified(const DXGI_ADAPTER_DESC1& adapter) noexcept {
    return adapter.VendorId == 0x10de && adapter.DeviceId == 0x2c05 &&
           !(adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
}

inline bool SupportsCompactPaletteFormats(ID3D12Device& device) {
    const auto supports_sampling = [&device](DXGI_FORMAT format) {
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
        constexpr auto required = D3D12_FORMAT_SUPPORT1_TEXTURE2D |
            D3D12_FORMAT_SUPPORT1_SHADER_LOAD | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE;
        return SUCCEEDED(device.CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) &&
               (support.Support1 & required) == required;
    };
    return supports_sampling(DXGI_FORMAT_R8_UNORM) && supports_sampling(DXGI_FORMAT_R8G8_UNORM) &&
           SupportsPaletteUintStore(&device, DXGI_FORMAT_R8_UINT) &&
           SupportsPaletteUintStore(&device, DXGI_FORMAT_R8G8_UINT);
}

struct PaletteExpansionViews {
    D3D12_SHADER_RESOURCE_VIEW_DESC source{};
    D3D12_UNORDERED_ACCESS_VIEW_DESC output{};
    uint32_t width = 0, height = 0;
};

inline bool ValidPaletteComponents(const PaletteChannels& channels) noexcept {
    if (channels.stored < 1 || channels.stored > 2) return false;
    for (const auto component : channels.components)
        if (component >= channels.stored && component != 4 && component != 5) return false;
    return true;
}

inline uint32_t PaletteComponentBits(const PaletteChannels& channels) noexcept {
    uint32_t mapping = 0;
    for (unsigned i=0;i<4;++i) mapping |= uint32_t(channels.components[i]) << (3 * i);
    return mapping;
}

inline std::optional<PaletteExpansionViews> PlanPaletteExpansion(
    const D3D12_RESOURCE_DESC& source, const D3D12_RESOURCE_DESC& destination,
    uint32_t mip, const PaletteChannels& channels) noexcept {
    if (!ValidPaletteComponents(channels)) return {};
    const auto compact = channels.stored == 1 ? D3D12ImageDecodeStorage::R : D3D12ImageDecodeStorage::Rg;
    if (source.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        destination.Dimension != source.Dimension ||
        source.Format != D3D12DecodeTextureFormat(compact) ||
        destination.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS ||
        source.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE ||
        !(destination.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) ||
        source.SampleDesc.Count != 1 || destination.SampleDesc.Count != 1 ||
        source.DepthOrArraySize != 1 || destination.DepthOrArraySize != 1 ||
        source.Width != destination.Width || source.Height != destination.Height ||
        !source.Width || !source.Height || source.Width > 16384 || source.Height > 16384 ||
        source.MipLevels != destination.MipLevels || mip >= source.MipLevels || mip >= 15)
        return {};

    PaletteExpansionViews views;
    views.width = std::max(1u, uint32_t(source.Width >> mip));
    views.height = std::max(1u, source.Height >> mip);
    views.source.Format = D3D12DecodeIntegerFormat(compact);
    views.source.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    views.source.Texture2D.MostDetailedMip = mip;
    views.source.Texture2D.MipLevels = 1;
    views.source.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    views.output.Format = DXGI_FORMAT_R8G8B8A8_UINT;
    views.output.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    views.output.Texture2D.MipSlice = mip;
    return views;
}

} // namespace temp_recomp
