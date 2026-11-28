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
// Device and window initialization adapted from runtime/gpu/d3d12.cpp in the
// bundled runtime, including the project's display-buffer selection.
#include "d3d12_bootstrap.h"
#include "d3d12_display_buffers.h"

#include <algorithm>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <utility>

namespace temp_recomp {

using Microsoft::WRL::ComPtr;

D3D12DeviceInitialization InitializeD3D12Device(bool debug_layer) noexcept {
    if (debug_layer) {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    }

    D3D12DeviceInitialization result{S_OK, D3D12DeviceStage::Factory};
    ComPtr<IDXGIFactory4> factory;
    result.status = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
    if (FAILED(result.status)) return result;

    ComPtr<IDXGIFactory6> factory6;
    ComPtr<IDXGIAdapter1> adapter;
    if (SUCCEEDED(factory.As(&factory6))) {
        factory6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                             IID_PPV_ARGS(&adapter));
    }

    result.stage = D3D12DeviceStage::Device;
    ComPtr<ID3D12Device> device;
    result.status = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
    if (FAILED(result.status)) {
        adapter.Reset();
        result.status = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
        if (FAILED(result.status)) return result;
    }
    result.preferred_adapter = adapter != nullptr;
    if (adapter) adapter->GetDesc1(&result.adapter);

    result.stage = D3D12DeviceStage::Queue;
    D3D12_COMMAND_QUEUE_DESC direct{};
    direct.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    result.status = device->CreateCommandQueue(&direct, IID_PPV_ARGS(&queue));
    if (FAILED(result.status)) return result;

    ComPtr<IDXGIFactory5> factory5;
    BOOL tearing = FALSE;
    if (SUCCEEDED(factory.As(&factory5))) {
        factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing));
    }

    result.factory = std::move(factory);
    result.device = std::move(device);
    result.queue = std::move(queue);
    result.tearing = tearing != FALSE;
    result.stage = D3D12DeviceStage::Ready;
    return result;
}

bool IsD3D12HardwareDevice(IDXGIFactory4& factory, ID3D12Device& device) noexcept {
    ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 desc{};
    return SUCCEEDED(factory.EnumAdapterByLuid(device.GetAdapterLuid(), IID_PPV_ARGS(&adapter))) &&
           SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
}

HRESULT CreateD3D12SwapChain(IDXGIFactory4& factory, ID3D12CommandQueue& queue, HWND window,
                             bool prefer_two_buffers, bool tearing, D3D12SwapChain& output) noexcept {
    RECT client{};
    if (!GetClientRect(window, &client)) {
        const auto error = GetLastError();
        return error ? HRESULT_FROM_WIN32(error) : E_FAIL;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = std::max<LONG>(client.right - client.left, 1);
    desc.Height = std::max<LONG>(client.bottom - client.top, 1);
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = prefer_two_buffers ? 2 : D3D12DisplayBuffers::MaximumCount;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    ComPtr<IDXGISwapChain1> first;
    auto status = factory.CreateSwapChainForHwnd(&queue, window, &desc, nullptr, nullptr, &first);
    if (FAILED(status) && prefer_two_buffers) {
        desc.BufferCount = D3D12DisplayBuffers::MaximumCount;
        status = factory.CreateSwapChainForHwnd(&queue, window, &desc, nullptr, nullptr, &first);
    }
    if (FAILED(status)) return status;
    factory.MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);

    ComPtr<IDXGISwapChain3> chain;
    status = first.As(&chain);
    if (FAILED(status)) return status;
    output = {std::move(chain), desc.Width, desc.Height, desc.BufferCount};
    return status;
}

} // namespace temp_recomp

