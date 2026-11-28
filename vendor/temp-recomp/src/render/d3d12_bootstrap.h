#pragma once

#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

namespace temp_recomp {

enum class D3D12DeviceStage { Factory, Device, Queue, Ready };

struct D3D12DeviceInitialization {
    HRESULT status;
    D3D12DeviceStage stage;
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    DXGI_ADAPTER_DESC1 adapter{};
    bool preferred_adapter = false;
    bool tearing = false;
};

D3D12DeviceInitialization InitializeD3D12Device(bool debug_layer) noexcept;
bool IsD3D12HardwareDevice(IDXGIFactory4& factory, ID3D12Device& device) noexcept;

struct D3D12SwapChain {
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain;
    UINT width = 0;
    UINT height = 0;
    UINT buffer_count = 0;
};

// A failed creation leaves the caller's output intact.
HRESULT CreateD3D12SwapChain(IDXGIFactory4& factory, ID3D12CommandQueue& queue, HWND window,
                             bool prefer_two_buffers, bool tearing, D3D12SwapChain& output) noexcept;

} // namespace temp_recomp

