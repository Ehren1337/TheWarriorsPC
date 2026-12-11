#pragma once

#include <array>
#include <utility>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

namespace temp_recomp {

inline constexpr bool PreferTwoDisplayBuffers(bool host_paces, UINT fps_cap, bool windowed,
                                              bool vsync, bool allow_tearing,
                                              bool allow_vsync = false) noexcept {
    return host_paces && fps_cap && fps_cap <= 60 && windowed && allow_tearing &&
           (!vsync || allow_vsync);
}

// Presentation surfaces are indexed by DXGI. Command allocators, uploads,
// descriptors and their fences stay with the renderer's separate frame ring.
class D3D12DisplayBuffers {
public:
    static constexpr UINT MaximumCount = 3;
    explicit D3D12DisplayBuffers(bool two = false) noexcept : count_(two ? 2 : MaximumCount) {}

    UINT Count() const noexcept { return count_; }

    HRESULT Acquire(IDXGISwapChain3& swap, ID3D12Device& device,
                    D3D12_CPU_DESCRIPTOR_HANDLE start, UINT stride) {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        auto result = swap.GetDesc1(&desc);
        if (FAILED(result)) return result;
        if (desc.BufferCount != count_) return E_INVALIDARG;
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, MaximumCount> next;
        for (UINT index = 0; index < count_; ++index) {
            result = swap.GetBuffer(index, IID_PPV_ARGS(&next[index]));
            if (FAILED(result)) return result;
        }
        for (UINT index = 0; index < count_; ++index)
            device.CreateRenderTargetView(next[index].Get(), nullptr, {start.ptr + SIZE_T(index) * stride});
        buffers_ = std::move(next);
        return S_OK;
    }

    ID3D12Resource* Get(UINT index) const noexcept {
        return index < count_ ? buffers_[index].Get() : nullptr;
    }

    void Reset() noexcept {
        for (auto& buffer : buffers_) buffer.Reset();
    }

private:
    UINT count_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, MaximumCount> buffers_;
};

}  // namespace temp_recomp
