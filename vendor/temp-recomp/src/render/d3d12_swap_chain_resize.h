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
// Adapted from the project's bundled D3D12 renderer and its resize recovery.
#pragma once

#include "d3d12_display_buffers.h"
#include "d3d12_hdr_settings.h"

namespace temp_recomp {

inline constexpr DXGI_FORMAT D3D12HdrSwapChainFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
inline constexpr DXGI_COLOR_SPACE_TYPE D3D12HdrSwapChainColorSpace = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;

enum class D3D12ResizeOutcome { Resized, Recovered, Failed, AcquireFailed };

struct D3D12ResizeRequest {
    UINT width, height;
    UINT previous_width, previous_height;
    D3D12HdrMode hdr_mode;
    bool previous_hdr;
    bool tearing;
};

struct D3D12ResizeOutput {
    bool known;
    bool hdr;
};

struct D3D12ResizeResult {
    D3D12ResizeOutcome outcome = D3D12ResizeOutcome::Failed;
    HRESULT resize_error = S_OK;
    HRESULT acquire_error = S_OK;
    HRESULT hdr_status = S_OK;
    UINT width = 0, height = 0;
    bool hdr = false;
    bool hdr_on_sdr = false;
    bool output_known = false;
    const char* sdr_reason = "";
};

// The caller drains all submitted back-buffer and composite work before
// entering this transaction. Only acquired swap-chain buffers can be published.
template<class QueryOutput, class MakeComposite, class ReleaseComposite>
D3D12ResizeResult ResizeD3D12SwapChain(
    IDXGISwapChain3& swap, ID3D12Device& device, D3D12DisplayBuffers& buffers,
    D3D12_CPU_DESCRIPTOR_HANDLE first_rtv, UINT rtv_stride, const D3D12ResizeRequest& request,
    QueryOutput query_output, MakeComposite make_composite, ReleaseComposite release_composite) {
    buffers.Reset();
    release_composite();
    const auto output = query_output();
    const UINT flags = request.tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    D3D12ResizeResult result;
    result.output_known = output.known;
    result.sdr_reason = request.hdr_mode == D3D12HdrMode::Off ? "turned off in settings" :
        output.known ? "this display is SDR or has HDR off in Windows" : "the display could not be queried";

    const auto acquire = [&](D3D12ResizeOutcome outcome, bool hdr) {
        result.acquire_error = buffers.Acquire(swap, device, first_rtv, rtv_stride);
        if (FAILED(result.acquire_error)) {
            result.outcome = D3D12ResizeOutcome::AcquireFailed;
            return result;
        }
        const auto actual = buffers.Get(0)->GetDesc();
        result.outcome = outcome;
        result.width = static_cast<UINT>(actual.Width);
        result.height = actual.Height;
        result.hdr = hdr;
        result.hdr_on_sdr = hdr && output.known && !output.hdr;
        return result;
    };

    bool resized_hdr_buffers = false;
    if (request.hdr_mode == D3D12HdrMode::On || (request.hdr_mode == D3D12HdrMode::Auto && output.hdr)) {
        if (!make_composite(request.width, request.height)) {
            result.sdr_reason = "the HDR pass could not be set up";
        } else if (FAILED(result.hdr_status = swap.ResizeBuffers(
                       buffers.Count(), request.width, request.height, D3D12HdrSwapChainFormat, flags))) {
            result.sdr_reason = "the HDR swap chain could not be made";
        } else {
            resized_hdr_buffers = true;
            UINT support = 0;
            if (FAILED(result.hdr_status = swap.CheckColorSpaceSupport(D3D12HdrSwapChainColorSpace, &support)) ||
                !(support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) ||
                FAILED(result.hdr_status = swap.SetColorSpace1(D3D12HdrSwapChainColorSpace))) {
                result.sdr_reason = "the swap chain refused the HDR colour space";
            } else {
                return acquire(D3D12ResizeOutcome::Resized, true);
            }
        }
    }

    release_composite();
    result.resize_error = swap.ResizeBuffers(
        buffers.Count(), request.width, request.height, DXGI_FORMAT_B8G8R8A8_UNORM, flags);
    if (FAILED(result.resize_error)) {
        DXGI_SWAP_CHAIN_DESC1 old{};
        const auto format = request.previous_hdr ? D3D12HdrSwapChainFormat : DXGI_FORMAT_B8G8R8A8_UNORM;
        if (!resized_hdr_buffers && SUCCEEDED(device.GetDeviceRemovedReason()) &&
            SUCCEEDED(swap.GetDesc1(&old)) && old.Width == request.previous_width &&
            old.Height == request.previous_height && old.Format == format &&
            (!request.previous_hdr || make_composite(old.Width, old.Height))) {
            return acquire(D3D12ResizeOutcome::Recovered, request.previous_hdr);
        }
        return result;
    }

    // ResizeBuffers can leave the previous colour space selected.
    if (request.previous_hdr) {
        result.resize_error = swap.SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        if (FAILED(result.resize_error)) return result;
    }
    return acquire(D3D12ResizeOutcome::Resized, false);
}

} // namespace temp_recomp
