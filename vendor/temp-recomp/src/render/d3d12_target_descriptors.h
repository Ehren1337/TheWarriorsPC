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
// CPU target descriptor ownership adapted from the project's bundled renderer.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <array>
#include <cassert>
#include <cstdint>
#include <span>
#include <utility>

#include "target_view_retirement.h"

namespace temp_recomp {

template<unsigned ColorCount, unsigned DepthCount, unsigned DisplayCount>
class D3D12TargetDescriptors {
    static_assert(ColorCount > 0 && ColorCount <= 65536);
    static_assert(DepthCount > 0 && DepthCount <= 65536);

    class FreeSlots {
        std::span<uint16_t> recycled_;
        unsigned next_ = 0;
        unsigned count_ = 0;

    public:
        explicit FreeSlots(std::span<uint16_t> slots) noexcept : recycled_(slots) {}

        bool HasRoom() const noexcept { return count_ || next_ < recycled_.size(); }

        unsigned Next() const noexcept {
            assert(HasRoom());
            return count_ ? recycled_[count_ - 1] : next_;
        }

        unsigned Take() noexcept {
            assert(HasRoom());
            if (count_) return recycled_[--count_];
            return next_++;
        }

        void push_back(unsigned slot) noexcept {
            assert(slot < next_ && count_ < next_);
            recycled_[count_++] = static_cast<uint16_t>(slot);
        }
    };

    using Heap = Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>;
    Heap color_heap_;
    Heap depth_heap_;
    D3D12_CPU_DESCRIPTOR_HANDLE color_start_{};
    D3D12_CPU_DESCRIPTOR_HANDLE depth_start_{};
    unsigned color_stride_ = 0;
    unsigned depth_stride_ = 0;
    std::array<uint16_t, ColorCount> color_slots_;
    std::array<uint16_t, DepthCount> depth_slots_;
    FreeSlots color_{color_slots_};
    FreeSlots depth_{depth_slots_};

public:
    D3D12TargetDescriptors() noexcept = default;
    D3D12TargetDescriptors(const D3D12TargetDescriptors&) = delete;
    D3D12TargetDescriptors& operator=(const D3D12TargetDescriptors&) = delete;

    HRESULT Initialize(ID3D12Device& device) noexcept {
        if (color_heap_) return E_UNEXPECTED;
        Heap color, depth;
        const D3D12_DESCRIPTOR_HEAP_DESC color_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, ColorCount + DisplayCount};
        const D3D12_DESCRIPTOR_HEAP_DESC depth_desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, DepthCount};
        auto result = device.CreateDescriptorHeap(&color_desc, IID_PPV_ARGS(&color));
        if (FAILED(result)) return result;
        result = device.CreateDescriptorHeap(&depth_desc, IID_PPV_ARGS(&depth));
        if (FAILED(result)) return result;

        color_start_ = color->GetCPUDescriptorHandleForHeapStart();
        depth_start_ = depth->GetCPUDescriptorHandleForHeapStart();
        color_stride_ = device.GetDescriptorHandleIncrementSize(color_desc.Type);
        depth_stride_ = device.GetDescriptorHandleIncrementSize(depth_desc.Type);
        color_heap_ = std::move(color);
        depth_heap_ = std::move(depth);
        return S_OK;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE Color(unsigned slot) const noexcept {
        assert(slot < ColorCount);
        return {color_start_.ptr + SIZE_T(slot) * color_stride_};
    }

    D3D12_CPU_DESCRIPTOR_HANDLE Depth(unsigned slot) const noexcept {
        assert(slot < DepthCount);
        return {depth_start_.ptr + SIZE_T(slot) * depth_stride_};
    }

    D3D12_CPU_DESCRIPTOR_HANDLE Display(unsigned slot) const noexcept {
        assert(slot < DisplayCount);
        return {color_start_.ptr + SIZE_T(ColorCount + slot) * color_stride_};
    }

    unsigned ColorStride() const noexcept { return color_stride_; }
    bool HasRoom(bool depth) const noexcept { return (depth ? depth_ : color_).HasRoom(); }
    unsigned Take(bool depth) noexcept { return (depth ? depth_ : color_).Take(); }
    void Return(bool depth, unsigned slot) noexcept { (depth ? depth_ : color_).push_back(slot); }

    // D3D12 copies CPU target descriptors into the command list during recording.
    D3D12_CPU_DESCRIPTOR_HANDLE BorrowColor() const noexcept { return Color(color_.Next()); }

    template<class RetainedResources, class Resource>
    void Retire(RetainedResources& retained, bool depth, unsigned slot, const Resource& resource,
                const Resource& feedback) {
        RetireTargetView(retained, depth ? depth_ : color_, slot, resource, feedback);
    }
};

} // namespace temp_recomp
