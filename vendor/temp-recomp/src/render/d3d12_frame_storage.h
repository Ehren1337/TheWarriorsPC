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

#pragma once

#include "bounded_geometry_ranges.h"
#include "d3d12_sampler_arena.h"
#include "d3d12_srv_frame_storage.h"
#include "d3d12_texture_array.h"
#include "d3d12_upload_pages.h"
#include "submitted_frame_resources.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace temp_recomp {

class GeometryResource;
struct D3D12GeometryArena;

// All storage retained by one D3D12 command allocator slot. The adapter
// chooses when and where to record, and supplies that queue's real fences.
template<uint32_t DescriptorsPerSlot>
struct D3D12FrameStorage {
    static_assert(DescriptorsPerSlot > 0);

    Microsoft::WRL::ComPtr<ID3D12Resource> upload;
    uint8_t* map = nullptr;
    uint64_t used = 0;
    uint64_t capacity = 0, grow_to = 0;
    D3D12_GPU_VIRTUAL_ADDRESS upload_gpu = 0;
    uint64_t fence = 0;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> garbage;
    std::vector<std::shared_ptr<D3D12TextureArray::Slice>> array_slices;
    std::vector<std::shared_ptr<const GeometryResource>> geometry_resources;
    D3D12SrvCursor srv{0, DescriptorsPerSlot, 0};
    bool upload_spilled = false;
    D3D12UploadPages upload_pages;
    std::vector<Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>> srv_spills;
    D3D12SrvFrameStorage srv_storage;
    D3D12SamplerOwners sampler_heaps;

    void RetainGeometryReadback(
        const Microsoft::WRL::ComPtr<ID3D12Resource>& destination,
        const std::shared_ptr<D3D12GeometryArena>& source,
        const std::shared_ptr<const GeometryRanges::Lease>& range) {
        geometry_readbacks_.push_back({source, range, destination});
    }

    void Submitted(uint64_t value) noexcept {
        fence = value;
        submitted_resources_.Seal(value, garbage.size());
        submitted_geometry_.Seal(value, geometry_resources.size());
        submitted_readbacks_.Seal(value, geometry_readbacks_.size());
        submitted_slices_.Seal(value, array_slices.size());
    }

    // After a command allocator reset has proved completion. The caller may
    // now reset its upload and descriptor cursors for this slot.
    bool ReleaseCompletedReferences(uint64_t completed) noexcept {
        if (completed == UINT64_MAX || completed < fence)
            return false;
        array_slices.clear();
        garbage.clear();
        geometry_resources.clear();
        geometry_readbacks_.clear();
        submitted_slices_.Reset();
        submitted_resources_.Reset();
        submitted_geometry_.Reset();
        submitted_readbacks_.Reset();
        return true;
    }

    // Also used when a restarted command list can reclaim just its uploads.
    // Descriptor and sampler ownership then remains with the submitted slot.
    bool ResetCompletedUploadPages(uint64_t completed) noexcept {
        if (!upload_pages.Reset(completed, fence, true)) return false;
        used = 0;
        return true;
    }

    // The old allocator epoch has completed. A null fixed primary selects
    // adaptive SRV storage. Both modes retire the slot's bound sampler pages.
    HRESULT ResetCompletedDescriptors(
        uint64_t completed, uint32_t slot, ID3D12Device& device,
        ID3D12DescriptorHeap* fixed_primary,
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& active) {
        if (completed == UINT64_MAX) return DXGI_ERROR_DEVICE_REMOVED;
        if (completed < fence) return DXGI_ERROR_WAS_STILL_DRAWING;
        if (fixed_primary && slot > (UINT32_MAX - DescriptorsPerSlot) / DescriptorsPerSlot)
            return E_INVALIDARG;

        upload_spilled = false;
        if (fixed_primary) srv_spills.clear();
        sampler_heaps.clear();
        if (fixed_primary) {
            active = fixed_primary;
            srv = {0, DescriptorsPerSlot, slot * DescriptorsPerSlot};
            return S_OK;
        }
        return srv_storage.Begin(completed, fence, srv, active, srv_spills,
            [&device](uint32_t count, Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& heap) {
                return CreateD3D12SrvPage(&device, count, heap);
            });
    }

    // Only for an inactive recording slot. A changed ownership list must
    // survive to allocator reset, even when its last sealed fence has finished.
    size_t RetireInactiveReferences(uint64_t completed, bool retire, bool measure) noexcept {
        const size_t ready = measure && submitted_resources_.Ready(completed, garbage.size())
            ? garbage.size() : 0;
        if (retire) {
            submitted_geometry_.RetireCompleted(completed, geometry_resources);
            submitted_readbacks_.RetireCompleted(completed, geometry_readbacks_);
            submitted_resources_.RetireCompleted(completed, garbage);
            submitted_slices_.RetireCompleted(completed, array_slices);
        }
        return ready;
    }

private:
    struct GeometryReadbackOwners {
        std::shared_ptr<D3D12GeometryArena> source;
        std::shared_ptr<const GeometryRanges::Lease> range;
        Microsoft::WRL::ComPtr<ID3D12Resource> destination;
    };

    std::vector<GeometryReadbackOwners> geometry_readbacks_;
    SubmittedFrameResources submitted_resources_;
    SubmittedFrameResources submitted_geometry_;
    SubmittedFrameResources submitted_slices_;
    SubmittedFrameResources submitted_readbacks_;
};

} // namespace temp_recomp
