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
// Presentation state from the project's bundled D3D12 renderer.
#pragma once

#include "d3d12_bootstrap.h"
#include "d3d12_display_output.h"
#include "d3d12_swap_chain_resize.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

namespace temp_recomp {

// Owns the DXGI chain, its views' backing resources, and the published
// display state. The caller owns the RTV heap, composite and render queue,
// and supplies a drain that waits for every use before any resize.
class D3D12Display {
public:
    D3D12Display() = default;
    D3D12Display(const D3D12Display&) = delete;
    D3D12Display& operator=(const D3D12Display&) = delete;

    HRESULT Create(IDXGIFactory4& factory, ID3D12CommandQueue& queue, HWND window,
                   bool prefer_two_buffers, bool tearing) noexcept {
        if (chain_) return DXGI_ERROR_INVALID_CALL;
        D3D12SwapChain next;
        const auto result = CreateD3D12SwapChain(factory, queue, window, prefer_two_buffers, tearing, next);
        if (FAILED(result)) return result;

        chain_ = std::move(next.chain);
        buffers_ = D3D12DisplayBuffers(next.buffer_count == 2);
        width_ = next.width;
        height_ = next.height;
        tearing_ = tearing;
        return result;
    }

    HRESULT AcquireViews(ID3D12Device& device, D3D12_CPU_DESCRIPTOR_HANDLE first_rtv, UINT stride) {
        return chain_ ? buffers_.Acquire(*chain_.Get(), device, first_rtv, stride) : E_UNEXPECTED;
    }

    bool RefreshOutput(HWND window, IDXGIFactory1& factory) noexcept {
        return chain_ && output_.Refresh(window, factory, *chain_.Get());
    }

    template<class Drain, class MakeComposite, class ReleaseComposite>
    std::optional<D3D12ResizeResult> ResizeIfNeeded(
        HWND window, IDXGIFactory1& factory, ID3D12Device& device,
        D3D12_CPU_DESCRIPTOR_HANDLE first_rtv, UINT rtv_stride,
        D3D12HdrMode mode, uint64_t presents, Drain drain,
        MakeComposite make_composite, ReleaseComposite release_composite) {
        RECT client{};
        if (!chain_ || !GetClientRect(window, &client)) return std::nullopt;
        const auto width = static_cast<UINT>((std::max<LONG>)(client.right - client.left, 1));
        const auto height = static_cast<UINT>((std::max<LONG>)(client.bottom - client.top, 1));
        const bool same = width == width_ && height == height_ && mode == hdr_mode_;
        if (same && (mode == D3D12HdrMode::Off || !output_.Changed(window))) return std::nullopt;
        if (resize_retry_at_ && presents < resize_retry_at_) return std::nullopt;

        drain();
        const auto result = ResizeD3D12SwapChain(*chain_.Get(), device, buffers_, first_rtv, rtv_stride,
            {width, height, width_, height_, mode, hdr_, tearing_},
            [&] {
                const bool known = RefreshOutput(window, factory);
                return D3D12ResizeOutput{known, output_.UsesPq()};
            }, make_composite, release_composite);
        if (result.outcome == D3D12ResizeOutcome::Recovered) {
            // Avoid draining all GPU work each frame after a persistent refusal.
            resize_retry_at_ = presents + 8;
        } else if (result.outcome == D3D12ResizeOutcome::Resized) {
            width_ = result.width;
            height_ = result.height;
            hdr_ = result.hdr;
            hdr_on_sdr_ = result.hdr_on_sdr;
            hdr_mode_ = mode;
            resize_retry_at_ = 0;
        }
        return result;
    }

    UINT Width() const noexcept { return width_; }
    UINT Height() const noexcept { return height_; }
    UINT BufferCount() const noexcept { return buffers_.Count(); }
    // Call after acquiring views for the current swap chain.
    UINT CurrentBufferIndex() const noexcept { return chain_->GetCurrentBackBufferIndex(); }
    ID3D12Resource* Buffer(UINT index) const noexcept { return buffers_.Get(index); }

    bool Hdr() const noexcept { return hdr_; }
    bool HdrOnSdr() const noexcept { return hdr_on_sdr_; }
    const D3D12DisplayOutput& Output() const noexcept { return output_; }

    HRESULT Present(bool vsync) noexcept {
        if (!buffers_.Get(0)) return E_UNEXPECTED;
        return chain_->Present(vsync ? 1 : 0, !vsync && tearing_ ? DXGI_PRESENT_ALLOW_TEARING : 0);
    }

private:
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain_;
    D3D12DisplayBuffers buffers_;
    D3D12DisplayOutput output_;
    UINT width_ = 0, height_ = 0;
    D3D12HdrMode hdr_mode_ = D3D12HdrMode::Off;
    bool hdr_ = false;
    bool hdr_on_sdr_ = false;
    bool tearing_ = false;
    uint64_t resize_retry_at_ = 0;
};

} // namespace temp_recomp

