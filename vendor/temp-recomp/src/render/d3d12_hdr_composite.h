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
// Owns the SDR intermediate used by the native HDR presentation pass.
#pragma once

#include "d3d12_fullscreen_commands.h"
#include "d3d12_render_target.h"

#include <cassert>
#include <utility>
#include <wrl/client.h>

namespace temp_recomp {

class D3D12HdrComposite {
public:
    static constexpr unsigned SourceCount = 4;

    D3D12HdrComposite() = default;
    D3D12HdrComposite(const D3D12HdrComposite&) = delete;
    D3D12HdrComposite& operator=(const D3D12HdrComposite&) = delete;

    template<class TargetDescriptors>
    HRESULT Create(ID3D12Device& device, TargetDescriptors& views, uint32_t width, uint32_t height) {
        if (texture_) return E_UNEXPECTED;
        if (!views.HasRoom(false)) return E_OUTOFMEMORY;

        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        auto desc = Texture2DDesc(Format, width, height);
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        D3D12_CLEAR_VALUE clear{};
        clear.Format = Format;
        clear.Color[3] = 1;
        Microsoft::WRL::ComPtr<ID3D12Resource> texture;
        const auto status = device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_RENDER_TARGET, &clear, IID_PPV_ARGS(&texture));
        if (FAILED(status)) return status;

        slot_ = views.Take(false);
        view_ = views.Color(slot_);
        device.CreateRenderTargetView(texture.Get(), nullptr, view_);
        texture_ = std::move(texture);
        state_ = D3D12_RESOURCE_STATE_RENDER_TARGET;
        return status;
    }

    // The view pool must be the one used by Create. The caller drains in-flight
    // use first, or releases an intermediate that was never submitted.
    template<class TargetDescriptors>
    void Release(TargetDescriptors& views) {
        if (!texture_) return;
        views.Return(false, slot_);
        texture_.Reset();
        view_ = {};
    }

    template<class Transition>
    D3D12_CPU_DESCRIPTOR_HANDLE BeginSdr(Transition&& transition) {
        assert(texture_);
        transition(texture_.Get(), state_, D3D12_RESOURCE_STATE_RENDER_TARGET);
        return view_;
    }

    template<class Transition>
    void BeginMapping(Transition&& transition) {
        assert(texture_);
        transition(texture_.Get(), state_, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    }

    template<class SourceView>
    void WriteSources(ID3D12Device& device, SourceView&& view) const {
        assert(texture_);
        for (unsigned index = 0; index < SourceCount; ++index)
            WriteD3D12FullscreenTexture(device, index == 0 ? texture_.Get() : nullptr, Format, view(index));
    }

private:
    static constexpr auto Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    Microsoft::WRL::ComPtr<ID3D12Resource> texture_;
    D3D12_RESOURCE_STATES state_ = D3D12_RESOURCE_STATE_RENDER_TARGET;
    D3D12_CPU_DESCRIPTOR_HANDLE view_{};
    unsigned slot_ = 0;
};

} // namespace temp_recomp

