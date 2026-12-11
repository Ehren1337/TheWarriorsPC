#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <memory>
#include <new>
#include <utility>

namespace temp_recomp {

// The renderer owns this batch on its submission thread. Commands referencing
// any admitted texture or placed heap must pass MakePendingResident before
// execution. The caller still owns resources through GPU completion.
class D3D12TextureResidency {
    using Texture = Microsoft::WRL::ComPtr<ID3D12Resource>;
    using Heap = Microsoft::WRL::ComPtr<ID3D12Heap>;
    // Textures and heaps consume the same fence-owned pointer slots.
    static constexpr UINT BatchCapacity = 64;
    // The measured renderer benefit begins with the 15-object opening batch.
    static constexpr UINT MinimumQueuedObjects = 15;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    using Pageables = std::array<Microsoft::WRL::ComPtr<ID3D12Pageable>, BatchCapacity>;
    struct QueuedBatch {
        Microsoft::WRL::ComPtr<ID3D12Device3> device;
        Microsoft::WRL::ComPtr<ID3D12Fence> ready;
        ID3D12CommandQueue* queue = nullptr;
        Pageables objects;
        UINT count = 0;
        UINT64 value = 0;
        bool wait_required = false;
    };

    Pageables pending_;
    std::unique_ptr<QueuedBatch> queued_;
    UINT count_ = 0;
    bool copy_supported_ = false;
    bool compute_supported_ = false;
    bool heap_supported_ = false;

    friend class D3D12SmallTexturePool;

    HRESULT CreateSmallHeap(ID3D12Device& device, const D3D12_HEAP_DESC& desc,
                            Heap& output, bool& deferred) noexcept {
        if (heap_supported_ && device_.Get() == &device && count_ < BatchCapacity) {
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

    ~D3D12TextureResidency() {
        if (queued_ && queued_->count) {
            // The list may have failed to close or queue its wait. The residency
            // fence is then the only completion that can release these references.
            while (queued_->ready->GetCompletedValue() < queued_->value) {
                if (queued_->device->GetDeviceRemovedReason() != S_OK) break;
                if (FAILED(queued_->ready->SetEventOnCompletion(queued_->value, nullptr))) Sleep(1);
            }
        }
    }

    void Initialize(ID3D12Device& device) noexcept {
        if (count_ || queued_) return;
        device_ = &device;
        D3D12_FEATURE_DATA_D3D12_OPTIONS7 options{};
        copy_supported_ = compute_supported_ = heap_supported_ =
            SUCCEEDED(device.CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &options, sizeof(options)));
    }

    bool EnableQueued(ID3D12CommandQueue& queue) noexcept {
        if (!device_ || queued_ || count_ || queue.GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
            return false;
        Microsoft::WRL::ComPtr<ID3D12Device> queue_device;
        if (FAILED(queue.GetDevice(IID_PPV_ARGS(&queue_device))) || queue_device.Get() != device_.Get())
            return false;
        auto batch = std::unique_ptr<QueuedBatch>(new (std::nothrow) QueuedBatch);
        if (!batch || FAILED(device_.As(&batch->device)) ||
            FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&batch->ready))))
            return false;
        batch->queue = &queue;
        queued_ = std::move(batch);
        return true;
    }

    HRESULT CollectCompleted() noexcept {
        if (!queued_ || !queued_->count || queued_->wait_required) return S_OK;
        const auto completed = queued_->ready->GetCompletedValue();
        if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
        if (completed >= queued_->value) {
            for (UINT i = 0; i < queued_->count; ++i) queued_->objects[i].Reset();
            queued_->count = 0;
        }
        return S_OK;
    }

    HRESULT OrderQueued() noexcept {
        if (!queued_ || !queued_->wait_required) return S_OK;
        const auto status = queued_->queue->Wait(queued_->ready.Get(), queued_->value);
        if (status != S_OK) return FAILED(status) ? status : E_UNEXPECTED;
        queued_->wait_required = false;
        return S_OK;
    }

    HRESULT TryCreate(ID3D12Device& device, const D3D12_RESOURCE_DESC& desc, Texture& output,
                      FirstWrite first_write = FirstWrite::Copy) noexcept {
        const bool compute = first_write == FirstWrite::Compute;
        bool& supported = compute ? compute_supported_ : copy_supported_;
        const auto flags = compute ? D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS : D3D12_RESOURCE_FLAG_NONE;
        if (!supported || device_.Get() != &device || count_ == BatchCapacity || desc.Flags != flags ||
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
        output = std::move(texture);
        return S_OK;
    }

    HRESULT MakePendingResident(ID3D12Device& device) noexcept {
        // An accepted residency request has its own fence. A failed
        // queue wait leaves it pending for the retry on the same native list.
        if (queued_ && queued_->wait_required) {
            if (device_.Get() != &device) return E_INVALIDARG;
            if (const auto status = OrderQueued(); FAILED(status)) return status;
        }
        if (const auto status = CollectCompleted(); FAILED(status)) return status;
        if (!count_) return S_OK;
        if (device_.Get() != &device) return E_INVALIDARG;

        std::array<ID3D12Pageable*, BatchCapacity> resources;
        for (UINT i = 0; i < count_; ++i) resources[i] = pending_[i].Get();
        if (queued_ && count_ >= MinimumQueuedObjects && !queued_->count &&
            queued_->value < UINT64_MAX - 1) {
            const auto next = queued_->value + 1;
            const auto result = queued_->device->EnqueueMakeResident(
                D3D12_RESIDENCY_FLAG_NONE, count_, resources.data(), queued_->ready.Get(), next);
            if (result == S_OK) {
                for (UINT i = 0; i < count_; ++i) queued_->objects[i] = std::move(pending_[i]);
                queued_->count = count_;
                queued_->value = next;
                queued_->wait_required = true;
                count_ = 0;
                return S_OK;
            }
            if (result != E_NOTIMPL && result != E_INVALIDARG)
                return FAILED(result) ? result : E_UNEXPECTED;
        }
        const auto status = device.MakeResident(count_, resources.data());
        if (status != S_OK) return FAILED(status) ? status : E_UNEXPECTED;

        for (UINT i = 0; i < count_; ++i) pending_[i].Reset();
        count_ = 0;
        return status;
    }
};

}  // namespace temp_recomp
