#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <utility>

namespace temp_recomp {

// The renderer owns this batch on its submission thread. Commands referencing
// any admitted texture or placed heap must pass MakePendingResident before
// execution. The caller still owns resources through GPU completion.
class D3D12TextureResidency {
    using Texture = Microsoft::WRL::ComPtr<ID3D12Resource>;
    using Heap = Microsoft::WRL::ComPtr<ID3D12Heap>;
    static constexpr UINT TextureLimit = 32;
    static constexpr UINT HeapLimit = 32;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    std::array<Microsoft::WRL::ComPtr<ID3D12Pageable>, TextureLimit + HeapLimit> pending_;
    UINT count_ = 0;
    UINT texture_count_ = 0;
    bool copy_supported_ = false;
    bool compute_supported_ = false;
    bool heap_supported_ = false;

    friend class D3D12SmallTexturePool;

    HRESULT CreateSmallHeap(ID3D12Device& device, const D3D12_HEAP_DESC& desc,
                            Heap& output, bool& deferred) noexcept {
        if (heap_supported_ && device_.Get() == &device && count_ - texture_count_ < HeapLimit) {
            auto nonresident = desc;
            nonresident.Flags |= D3D12_HEAP_FLAG_CREATE_NOT_RESIDENT;
            const auto status = device.CreateHeap(&nonresident, IID_PPV_ARGS(&output));
            if (status != E_INVALIDARG) {
                deferred = status == S_OK;
                return status;
            }
            heap_supported_ = false;
        }
        return device.CreateHeap(&desc, IID_PPV_ARGS(&output));
    }

    // Called after the new heap's first placement has attached its range lease.
    // Admission and publication run on the same submission thread.
    void KeepHeapForNextSubmit(ID3D12Heap& heap) noexcept {
        pending_[count_++] = &heap;
    }

public:
    enum class FirstWrite { Copy, Compute };

    D3D12TextureResidency() = default;
    D3D12TextureResidency(const D3D12TextureResidency&) = delete;
    D3D12TextureResidency& operator=(const D3D12TextureResidency&) = delete;

    void Initialize(ID3D12Device& device) noexcept {
        if (count_) return;
        device_ = &device;
        D3D12_FEATURE_DATA_D3D12_OPTIONS7 options{};
        copy_supported_ = compute_supported_ = heap_supported_ =
            SUCCEEDED(device.CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options, sizeof(options)));
    }

    HRESULT TryCreate(ID3D12Device& device, const D3D12_RESOURCE_DESC& desc, Texture& output,
                      FirstWrite first_write = FirstWrite::Copy) noexcept {
        const bool compute = first_write == FirstWrite::Compute;
        bool& supported = compute ? compute_supported_ : copy_supported_;
        const auto flags = compute ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        if (!supported || device_.Get() != &device || texture_count_ == TextureLimit || desc.Flags != flags ||
            desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.DepthOrArraySize != 1) return S_FALSE;
        if (compute && desc.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS &&
            desc.Format != DXGI_FORMAT_R8G8_TYPELESS && desc.Format != DXGI_FORMAT_R8_TYPELESS) return S_FALSE;
        if (output) return E_INVALIDARG;

        const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        Texture texture;
        const auto status = device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_CREATE_NOT_RESIDENT,
            &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&texture));
        if (FAILED(status)) {
            if (status == E_INVALIDARG) supported = false;
            return status;
        }
        if (!texture) return E_UNEXPECTED;

        pending_[count_++] = texture;
        ++texture_count_;
        output = std::move(texture);
        return S_OK;
    }

    HRESULT MakePendingResident(ID3D12Device& device) noexcept {
        if (!count_) return S_OK;
        if (device_.Get() != &device) return E_INVALIDARG;

        std::array<ID3D12Pageable*, TextureLimit + HeapLimit> resources;
        for (UINT i = 0; i < count_; ++i) resources[i] = pending_[i].Get();
        const auto status = device.MakeResident(count_, resources.data());
        if (status != S_OK) return FAILED(status) ? status : E_UNEXPECTED;

        for (UINT i = 0; i < count_; ++i) pending_[i].Reset();
        count_ = texture_count_ = 0;
        return status;
    }
};

}  // namespace temp_recomp
