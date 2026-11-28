#pragma once
// Native geometry backing adapted from runtime/gpu/d3d12.cpp, including
// its producer upload, suballocation and device-local arena behavior.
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

#include "bounded_geometry_ranges.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <d3d12.h>
#include <wrl/client.h>

namespace temp_recomp {

// Native mapped upload or device-local storage. The renderer retains the
// arena and its range leases together through the GPU submission fence.
struct D3D12GeometryArena {
    Microsoft::WRL::ComPtr<ID3D12Resource> res;
    std::shared_ptr<GeometryRanges> ranges;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_GENERIC_READ;
    uint8_t* mapped = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
    const size_t capacity;

    explicit D3D12GeometryArena(size_t bytes, size_t lease_limit = SIZE_MAX)
        : ranges(std::make_shared<GeometryRanges>(bytes, lease_limit)), capacity(bytes) {}

    ~D3D12GeometryArena() {
        if (mapped) res->Unmap(0, nullptr);
    }

    D3D12GeometryArena(const D3D12GeometryArena&) = delete;
    D3D12GeometryArena& operator=(const D3D12GeometryArena&) = delete;

    HRESULT Initialize(ID3D12Device& device, D3D12_HEAP_TYPE kind,
                       D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE) noexcept {
        if (res) return E_UNEXPECTED;
        if (kind != D3D12_HEAP_TYPE_UPLOAD && kind != D3D12_HEAP_TYPE_DEFAULT) return E_INVALIDARG;
        const D3D12_HEAP_PROPERTIES heap{kind};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = capacity;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = flags;
        const auto initial = kind == D3D12_HEAP_TYPE_UPLOAD
            ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COMMON;
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        const auto hr = device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
            &desc, initial, nullptr, IID_PPV_ARGS(&resource));
        if (FAILED(hr)) return hr;
        gpu = resource->GetGPUVirtualAddress();
        state = initial;
        res = std::move(resource);
        return S_OK;
    }

    HRESULT MapUpload() noexcept {
        if (!res || mapped) return E_UNEXPECTED;
        D3D12_RANGE reads{0, 0};
        void* data = nullptr;
        const auto hr = res->Map(0, &reads, &data);
        if (SUCCEEDED(hr)) mapped = static_cast<uint8_t*>(data);
        return hr;
    }
};

// The caller serializes producer entry. Only the newest upload arena has
// a strong reference here. Other arenas live with their submitted owners.
class D3D12ProducerGeometryPool {
public:
    D3D12ProducerGeometryPool() = default;
    D3D12ProducerGeometryPool(const D3D12ProducerGeometryPool&) = delete;
    D3D12ProducerGeometryPool& operator=(const D3D12ProducerGeometryPool&) = delete;

    struct Reservation {
        std::shared_ptr<D3D12GeometryArena> arena;
        std::shared_ptr<const GeometryRanges::Lease> slice;
    };

    Reservation Reserve(ID3D12Device& device, size_t bytes) {
        if (device_ && device_ != &device)
            throw std::invalid_argument("Native producer geometry pool belongs to another device");
        constexpr size_t minimum = 4u << 20;
        constexpr size_t alignment = 65536;
        if (!bytes || bytes > SIZE_MAX - (alignment - 1))
            throw std::length_error("Native producer geometry budget");

        Reservation result;
        for (auto it = available_.begin(); it != available_.end();) {
            auto arena = it->lock();
            if (!arena) {
                it = available_.erase(it);
                continue;
            }
            ++it;
            if (!result.slice) {
                if (auto slice = arena->ranges->Reserve(bytes))
                    result = {std::move(arena), std::move(slice)};
            }
        }
        if (result.slice) return result;

        const auto capacity = std::max(minimum, (bytes + alignment - 1) & ~(alignment - 1));
        auto arena = std::make_shared<D3D12GeometryArena>(capacity);
        if (FAILED(arena->Initialize(device, D3D12_HEAP_TYPE_UPLOAD)))
            throw std::runtime_error("Native producer geometry allocation failed");
        if (FAILED(arena->MapUpload()))
            throw std::runtime_error("Native producer geometry mapping failed");
        auto slice = arena->ranges->Reserve(bytes);
        if (!slice)
            throw std::logic_error("Native producer geometry range unavailable");
        available_.push_back(arena);
        current_ = arena;
        device_ = &device;
        return {std::move(arena), std::move(slice)};
    }

    // Read from the serialized producer, after any pending replay work is drained.
    // Count the whole backing of every live arena, including older leases.
    size_t CapacityBytes() const {
        size_t bytes = 0;
        for (const auto& available : available_) {
            if (const auto arena = available.lock()) {
                if (arena->capacity > SIZE_MAX - bytes)
                    throw std::overflow_error("Native producer geometry capacity overflow");
                bytes += arena->capacity;
            }
        }
        return bytes;
    }

private:
    ID3D12Device* device_ = nullptr;
    std::vector<std::weak_ptr<D3D12GeometryArena>> available_;
    std::shared_ptr<D3D12GeometryArena> current_;
};

} // namespace temp_recomp
