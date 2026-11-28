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
// Target view creation and initial clears adapted from the bundled renderer.
#pragma once

#include "d3d12_render_target.h"

namespace temp_recomp {

inline DXGI_FORMAT DepthView(DXGI_FORMAT storage) noexcept {
    switch (storage) {
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_D32_FLOAT;
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
    default: return DXGI_FORMAT_D24_UNORM_S8_UINT;
    }
}

inline DXGI_FORMAT StencilSample(DXGI_FORMAT storage) noexcept {
    switch (storage) {
    case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_UNKNOWN;
    case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_X32_TYPELESS_G8X24_UINT;
    default: return DXGI_FORMAT_X24_TYPELESS_G8_UINT;
    }
}

// The caller owns the slot and orders prior draws before recording a clear.
inline void CreateD3D12RenderTargetView(ID3D12Device& device, ID3D12Resource* resource,
                                        D3D12_CPU_DESCRIPTOR_HANDLE view, DXGI_FORMAT depth_storage,
                                        ID3D12GraphicsCommandList* commands) noexcept {
    if (depth_storage != DXGI_FORMAT_UNKNOWN) {
        D3D12_DEPTH_STENCIL_VIEW_DESC desc{};
        desc.Format = DepthView(depth_storage);
        desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device.CreateDepthStencilView(resource, &desc, view);
        if (commands) {
            auto flags = D3D12_CLEAR_FLAG_DEPTH;
            if (StencilSample(depth_storage) != DXGI_FORMAT_UNKNOWN) flags |= D3D12_CLEAR_FLAG_STENCIL;
            commands->ClearDepthStencilView(view, flags, D3D12InitialDepth(depth_storage), 0, 0, nullptr);
        }
    } else {
        device.CreateRenderTargetView(resource, nullptr, view);
        if (commands) {
            const float transparent_black[4]{};
            commands->ClearRenderTargetView(view, transparent_black, 0, nullptr);
        }
    }
}

} // namespace temp_recomp
