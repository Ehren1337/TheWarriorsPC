#pragma once
// Sampled resource setup from the bundled XboxXBERecomp D3D12 runtime.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>

namespace temp_recomp {

struct D3D12SampledTextureDescription {
    D3D12_RESOURCE_DESC resource;
    uint32_t levels;
};

inline D3D12SampledTextureDescription DescribeD3D12SampledTexture(DXGI_FORMAT format, uint32_t width, uint32_t height,
    uint32_t depth, uint32_t levels, bool cube, bool block_compressed) noexcept {
    if (block_compressed && ((width | height) & 3)) {
        width = (width + 3) & ~3u;
        height = (height + 3) & ~3u;
        levels = 1;
    }
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = depth > 1 ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = UINT16(cube ? 6 : depth);
    desc.MipLevels = UINT16(levels);
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    return {desc, levels};
}

// The caller owns placement, residency and the lifetime of any prior texture.
inline HRESULT CreateD3D12CommittedSampledTexture(ID3D12Device& device, const D3D12_RESOURCE_DESC& desc,
    Microsoft::WRL::ComPtr<ID3D12Resource>& output) noexcept {
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    return device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(output.ReleaseAndGetAddressOf()));
}

// Keep non-shape fields of an existing view, including its component mapping.
inline void SetD3D12SampledTextureView(DXGI_FORMAT format, uint32_t levels, bool cube, bool volume,
    D3D12_SHADER_RESOURCE_VIEW_DESC& view) noexcept {
    view.Format = format;
    if (cube) {
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
        view.TextureCube.MipLevels = levels;
    } else if (volume) {
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
        view.Texture3D.MipLevels = levels;
    } else {
        view.Texture2D.MipLevels = levels;
    }
}

} // namespace temp_recomp
