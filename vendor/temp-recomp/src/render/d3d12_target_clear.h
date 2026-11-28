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
// Xbox target clear policy from the project's bundled D3D12 renderer.
#pragma once

#include "d3d12_render_target_view.h"
#include "target_axis_projection.h"
#include "xbox_fragment_values.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace temp_recomp {

struct XboxClearViewport {
    uint32_t x, y, width, height;
};

class D3D12TargetClearRects {
public:
    std::span<const D3D12_RECT> Project(TargetAxisProjection x, TargetAxisProjection y,
        XboxClearViewport viewport, uint32_t count, const uint8_t* guest_rects) {
        const auto project = [&](int32_t left, int32_t top, int32_t right, int32_t bottom) {
            // A rectangle spanning the logical frame also spans its widened target.
            return D3D12_RECT{LONG(left <= 0 ? 0 : x.Boundary(left)), LONG(y.Boundary(top)),
                LONG(right >= int32_t(x.logical_extent) ? x.native_extent : x.Boundary(right)),
                LONG(y.Boundary(bottom))};
        };
        if (!count || !guest_rects) {
            inline_[0] = project(int32_t(viewport.x), int32_t(viewport.y),
                int32_t(viewport.x + viewport.width), int32_t(viewport.y + viewport.height));
            return {inline_.data(), 1};
        }
        auto* destination = inline_.data();
        if (count > inline_.size()) {
            overflow_.resize(count);
            destination = overflow_.data();
        }
        for (uint32_t i = 0; i < count; ++i) {
            int32_t rectangle[4];
            std::memcpy(rectangle, guest_rects + size_t(i) * sizeof(rectangle), sizeof(rectangle));
            destination[i] = project(rectangle[0], rectangle[1], rectangle[2], rectangle[3]);
        }
        return {destination, count};
    }

private:
    std::array<D3D12_RECT, 4> inline_;
    std::vector<D3D12_RECT> overflow_;
};

inline D3D12_CLEAR_FLAGS SelectD3D12DepthClear(DXGI_FORMAT storage, bool depth, bool stencil) noexcept {
    return D3D12_CLEAR_FLAGS((depth ? D3D12_CLEAR_FLAG_DEPTH : 0) |
        ((stencil && StencilSample(storage) != DXGI_FORMAT_UNKNOWN) ? D3D12_CLEAR_FLAG_STENCIL : 0));
}

inline void RecordD3D12DepthClear(ID3D12GraphicsCommandList& commands, D3D12_CPU_DESCRIPTOR_HANDLE view,
    D3D12_CLEAR_FLAGS flags, float depth, uint32_t stencil, std::span<const D3D12_RECT> rectangles) {
    commands.ClearDepthStencilView(view, flags, std::clamp(depth, 0.0f, 1.0f), UINT8(stencil),
        UINT(rectangles.size()), rectangles.data());
}

inline void RecordD3D12ColorClear(ID3D12GraphicsCommandList& commands, D3D12_CPU_DESCRIPTOR_HANDLE view,
    uint32_t argb, float range, std::span<const D3D12_RECT> rectangles) {
    auto color = DecodeXboxArgbUnorm(argb);
    if (range != 1)
        for (size_t i = 0; i < 3; ++i) color[i] /= range;
    commands.ClearRenderTargetView(view, color.data(), UINT(rectangles.size()), rectangles.data());
}

} // namespace temp_recomp
