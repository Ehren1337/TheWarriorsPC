#pragma once
// D3D12 submission adapted from the bundled runtime/gpu/d3d12.cpp, including
// project updates to concurrent fence publication and queue-tail draining.
// Copyright (c) 2026 TGP482
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "d3d12_fence_wait.h"
#include <atomic>
#include <span>
#include <utility>
#include <wrl/client.h>

namespace temp_recomp {

// The renderer serializes Initialize, Submit and Wait. Observers may read
// Submitted and the native fence while the owning renderer and its fence are alive.
class D3D12QueueFence {
    friend struct D3D12QueueFenceTestAccess;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    D3D12FenceEvent event_;
    std::atomic<uint64_t> submitted_{0};

public:
    HRESULT Initialize(ID3D12Device& device) noexcept {
        if (fence_) return E_UNEXPECTED;
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        const HRESULT status = device.CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
        if (FAILED(status)) return status;
        if (!event_.Create()) return HRESULT_FROM_WIN32(GetLastError());
        fence_ = std::move(fence);
        return S_OK;
    }

    explicit operator bool() const noexcept { return fence_ != nullptr; }
    ID3D12Fence* Get() const noexcept { return fence_.Get(); }
    ID3D12Fence* operator->() const noexcept { return Get(); }
    uint64_t Submitted() const noexcept { return submitted_.load(std::memory_order_acquire); }

    // Only the submission owner can reuse a snapshot taken by this fence.
    // If it already covered every queued signal, polling cannot retire more work.
    uint64_t RefreshCompletedValue(uint64_t observed) const noexcept {
        return observed >= Submitted() ? observed : fence_->GetCompletedValue();
    }

    // Empty submissions mark the tail of a queue with work from another caller.
    HRESULT Submit(ID3D12CommandQueue& queue, std::span<ID3D12CommandList* const> lists = {}) noexcept {
        const uint64_t previous = submitted_.load(std::memory_order_relaxed);
        // D3D12 reports this value on device removal. Never assign it to work.
        constexpr uint64_t removed = std::numeric_limits<uint64_t>::max();
        if (!fence_) return E_UNEXPECTED;
        if (previous >= removed - 1 || lists.size() > std::numeric_limits<UINT>::max())
            return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
        if (!lists.empty()) queue.ExecuteCommandLists(static_cast<UINT>(lists.size()), lists.data());
        const uint64_t next = previous + 1;
        const HRESULT status = queue.Signal(fence_.Get(), next);
        if (SUCCEEDED(status)) submitted_.store(next, std::memory_order_release);
        return status;
    }

    // Reuse the allocator only after a real completion on this queue. A failed
    // reset leaves the caller's completion snapshot, and its owners, intact.
    HRESULT ResetCompletedAllocator(ID3D12CommandAllocator& allocator, uint64_t required,
                                    uint64_t& completed) const noexcept {
        if (!fence_ || required > Submitted()) return E_INVALIDARG;
        const uint64_t observed = fence_->GetCompletedValue();
        if (observed == std::numeric_limits<uint64_t>::max()) return DXGI_ERROR_DEVICE_REMOVED;
        if (observed < required) return DXGI_ERROR_WAS_STILL_DRAWING;
        const HRESULT status = allocator.Reset();
        if (SUCCEEDED(status)) completed = observed;
        return status;
    }

    HRESULT Wait(uint64_t fence, DWORD timeout_ms = 5000, DWORD probe_ms = 0,
                 GpuCompletionProbe* probe = nullptr, DWORD spin_us = 0) const noexcept {
        if (fence > Submitted()) return E_INVALIDARG;
        return WaitForGpuCompletion(fence_.Get(), event_.Get(), fence, timeout_ms, probe_ms, probe, spin_us);
    }
};

} // namespace temp_recomp
