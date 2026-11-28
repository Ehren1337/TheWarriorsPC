#pragma once
// D3D12 recording adapted from the bundled runtime/gpu/d3d12.cpp, including
// the project's distinct command-list restart and fenced allocator reset paths.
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

#include "d3d12_queue_fence.h"

#include <array>
#include <cassert>
#include <utility>

namespace temp_recomp {

// One recording thread. The queue and its completion fence outlive this owner.
template<unsigned SlotCount>
class D3D12CommandRecording {
    static_assert(SlotCount > 0);
    enum class State { Empty, Recording, Closed, Idle, Submitted, Failed };
    struct Slot {
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
        uint64_t submitted = 0;
    };

    std::array<Slot, SlotCount> slots_;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list_;
    ID3D12CommandQueue* queue_ = nullptr;
    D3D12QueueFence* fence_ = nullptr;
    State state_ = State::Empty;
    unsigned active_ = 0;

public:
    D3D12CommandRecording() = default;
    D3D12CommandRecording(const D3D12CommandRecording&) = delete;
    D3D12CommandRecording& operator=(const D3D12CommandRecording&) = delete;

    HRESULT Initialize(ID3D12Device& device, ID3D12CommandQueue& queue, D3D12QueueFence& fence) noexcept {
        if (state_ != State::Empty) return E_UNEXPECTED;
        if (!fence || queue.GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return E_INVALIDARG;
        std::array<Slot, SlotCount> slots;
        for (auto& slot : slots) {
            const auto result = device.CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&slot.allocator));
            if (FAILED(result)) return result;
        }
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list;
        const auto result = device.CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slots[0].allocator.Get(),
            nullptr, IID_PPV_ARGS(&list));
        if (FAILED(result)) return result;
        slots_ = std::move(slots);
        list_ = std::move(list);
        queue_ = &queue;
        fence_ = &fence;
        state_ = State::Recording;
        return S_OK;
    }

    explicit operator bool() const noexcept { return list_ != nullptr; }
    ID3D12GraphicsCommandList* Get() const noexcept { return list_.Get(); }
    ID3D12GraphicsCommandList* operator->() const noexcept { return Get(); }

    const ID3D12CommandAllocator* Allocator(unsigned slot) const noexcept {
        assert(slot < SlotCount);
        return slots_[slot].allocator.Get();
    }

    uint64_t Submitted(unsigned slot) const noexcept {
        assert(slot < SlotCount);
        return slots_[slot].submitted;
    }

    HRESULT Close() noexcept {
        if (state_ != State::Recording) return E_UNEXPECTED;
        const auto result = list_->Close();
        state_ = SUCCEEDED(result) ? State::Closed : State::Failed;
        return result;
    }

    HRESULT Discard() noexcept {
        const auto result = Close();
        if (SUCCEEDED(result)) state_ = State::Idle;
        return result;
    }

    HRESULT SubmitClosed() noexcept {
        if (state_ != State::Closed) return E_UNEXPECTED;
        ID3D12CommandList* lists[]{list_.Get()};
        const auto result = fence_->Submit(*queue_, lists);
        // A failed signal may follow ExecuteCommandLists. Refuse further
        // allocator recycling when the submitted work cannot be accounted for.
        if (FAILED(result)) {
            state_ = State::Failed;
            return result;
        }
        slots_[active_].submitted = fence_->Submitted();
        state_ = State::Submitted;
        return result;
    }

    // Restart can reuse the native list while an earlier execution is pending.
    // This records into the selected allocator without resetting that allocator.
    HRESULT Restart(unsigned slot) noexcept {
        if (slot >= SlotCount) return E_INVALIDARG;
        if (state_ != State::Idle && state_ != State::Submitted) return E_UNEXPECTED;
        const auto result = list_->Reset(slots_[slot].allocator.Get(), nullptr);
        if (SUCCEEDED(result)) {
            active_ = slot;
            state_ = State::Recording;
        }
        return result;
    }

    HRESULT ResetCompletedAllocator(unsigned slot, uint64_t& completed) noexcept {
        if (slot >= SlotCount) return E_INVALIDARG;
        if (state_ == State::Empty || state_ == State::Failed ||
            ((state_ == State::Recording || state_ == State::Closed) && slot == active_)) return E_UNEXPECTED;
        auto& owner = slots_[slot];
        return fence_->ResetCompletedAllocator(*owner.allocator.Get(), owner.submitted, completed);
    }
};

} // namespace temp_recomp
