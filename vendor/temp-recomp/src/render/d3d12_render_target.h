/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
// Texture and target creation moved from the project's bundled renderer.
#pragma once

#include "floating_depth_clear.h"

#include <d3d12.h>
#include <wrl/client.h>

namespace temp_recomp {

inline D3D12_RESOURCE_DESC Texture2DDesc(DXGI_FORMAT format, uint64_t width, uint32_t height) noexcept {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    return desc;
}

inline float D3D12InitialDepth(DXGI_FORMAT storage) noexcept {
    return storage == DXGI_FORMAT_R32G8X24_TYPELESS ?
        StoreF24DepthCode(SourceF24ClearCode(1.0)) : 1.0f;
}

struct D3D12RenderTargetPlan {
    D3D12_RESOURCE_DESC texture;
    D3D12_CLEAR_VALUE clear;
    D3D12_RESOURCE_STATES initial_state;
};

inline D3D12RenderTargetPlan PlanD3D12RenderTarget(uint32_t width, uint32_t height,
                                                 DXGI_FORMAT storage, DXGI_FORMAT depth_view) noexcept {
    D3D12RenderTargetPlan plan{Texture2DDesc(storage, width, height), {}, D3D12_RESOURCE_STATE_RENDER_TARGET};
    plan.clear.Format = storage;
    if (depth_view == DXGI_FORMAT_UNKNOWN) {
        plan.texture.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    } else {
        plan.texture.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        plan.initial_state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
        plan.clear.Format = depth_view;
        plan.clear.DepthStencil.Depth = D3D12InitialDepth(storage);
    }
    return plan;
}

inline HRESULT CreateD3D12RenderTarget(ID3D12Device& device, const D3D12RenderTargetPlan& plan,
                                       Microsoft::WRL::ComPtr<ID3D12Resource>& resource,
                                       bool clear_before_use = false) noexcept {
    const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
    const auto create = [&](D3D12_HEAP_FLAGS flags) {
        return device.CreateCommittedResource(&heap, flags, &plan.texture, plan.initial_state,
                                              &plan.clear, IID_PPV_ARGS(resource.ReleaseAndGetAddressOf()));
    };
    // Drivers and older runtimes can decline the hint. Use the ordinary
    // committed allocation if it fails; the caller still initializes all planes.
    if (clear_before_use) {
        const auto status = create(D3D12_HEAP_FLAG_CREATE_NOT_ZEROED);
        if (SUCCEEDED(status)) return status;
    }
    return create(D3D12_HEAP_FLAG_NONE);
}

} // namespace temp_recomp
