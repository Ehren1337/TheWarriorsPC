#pragma once

#include "d3d12_geometry_compute.h"
#include "d3d12_upload.h"

#include <cstring>
#include <immintrin.h>
#include <memory>
#include <stdexcept>
#include <vector>

namespace temp_recomp {

// A single immutable output slice and an owned input packet. All index views
// share this work. Only the renderer thread records it. The caller retains the
// destination allocation and the frame upload until the actual GPU fence.
class D3D12OrderedGeometry {
public:
    static constexpr uint64_t MaxBytes = 8u<<20;
    static bool ValidInput(uint64_t bytes, uint32_t groups) noexcept {
        return bytes && bytes<=MaxBytes && bytes%4==0 && groups &&
            groups<=D3D12_CS_DISPATCH_MAX_THREAD_GROUPS_PER_DIMENSION;
    }

    static std::shared_ptr<D3D12OrderedGeometry> Create(
        std::shared_ptr<const D3D12GeometryCompute> kernel,
        std::vector<uint8_t> input,
        D3D12GeometryCompute::Slice output,
        std::shared_ptr<const void> output_owner,
        const D3D12GeometryCompute::Constants& constants,
        uint32_t groups) {
        return CreateShared(std::move(kernel), std::make_shared<const std::vector<uint8_t>>(std::move(input)),
                            output, std::move(output_owner), constants, groups);
    }

    static std::shared_ptr<D3D12OrderedGeometry> CreateShared(
        std::shared_ptr<const D3D12GeometryCompute> kernel,
        std::shared_ptr<const std::vector<uint8_t>> input,
        D3D12GeometryCompute::Slice output,
        std::shared_ptr<const void> output_owner,
        const D3D12GeometryCompute::Constants& constants,
        uint32_t groups) {
        if (!kernel || !output_owner || !input || !ValidInput(input->size(), groups) ||
            input->capacity()>MaxBytes || output.bytes>MaxBytes) return {};
        // Device validation can run on the guest producer. Keep driver FP
        // state changes out of the source instruction stream.
        struct RestoreFp {
            uint32_t saved = _mm_getcsr();
            ~RestoreFp() { _mm_setcsr(saved); }
        } restore;
        _mm_setcsr((restore.saved|0x1f80u)&~0x6000u);
        if (!kernel->SupportsTarget(output)) return {};
        return std::shared_ptr<D3D12OrderedGeometry>(new D3D12OrderedGeometry(std::move(kernel),
            std::move(input),output,std::move(output_owner),constants,groups));
    }

    // The renderer reserved a disjoint buffer range on its own device.
    static std::shared_ptr<D3D12OrderedGeometry> CreateCopy(
        std::shared_ptr<const std::vector<uint8_t>> input,
        D3D12GeometryCompute::Slice output,
        std::shared_ptr<const void> output_owner) {
        if (!output_owner || !output.resource || !input || input->empty() ||
            input->size() != output.bytes || input->capacity() > MaxBytes) return {};
        return std::shared_ptr<D3D12OrderedGeometry>(new D3D12OrderedGeometry(
            {}, std::move(input), output, std::move(output_owner), {}, 0));
    }

    bool MatchesTarget(ID3D12Resource* resource, uint64_t offset, uint64_t bytes) const noexcept {
        return target_.Get() == resource && output_.offset == offset && output_.bytes == bytes;
    }

    // Use this fixed footprint when publishing views. Recording releases the
    // packet bytes but does not change the identity or its recorded charge.
    size_t QueueBytes() const noexcept { return queue_bytes_; }
    bool Recorded() const noexcept { return recorded_; }
    bool UsesCompute() const noexcept { return bool(kernel_); }

    template<class Allocate>
    bool RecordOnce(ID3D12GraphicsCommandList* list,D3D12_RESOURCE_STATES& state,Allocate&& allocate) {
        if (recorded_) return false;
        const auto upload=allocate(input_->size(),D3D12_RAW_UAV_SRV_BYTE_ALIGNMENT);
        if (!upload.cpu || !upload.res)
            throw std::runtime_error("Ordered geometry has no renderer upload storage");
        std::memcpy(upload.cpu,input_->data(),input_->size());
        _mm_sfence();
        if (kernel_) {
            if (!kernel_->Record(list,{upload.res,upload.off,input_->size()},output_,state,constants_,groups_))
                throw std::runtime_error("Ordered geometry dispatch rejected");
        } else {
            if (upload.res == output_.resource ||
                (state != D3D12_RESOURCE_STATE_COMMON && state != D3D12_RESOURCE_STATE_GENERIC_READ))
                throw std::logic_error("Invalid ordered geometry copy target");
            const auto transition = [&](D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Transition = {target_.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
                list->ResourceBarrier(1, &barrier);
            };
            transition(state, D3D12_RESOURCE_STATE_COPY_DEST);
            list->CopyBufferRegion(target_.Get(), output_.offset, upload.res, upload.off, output_.bytes);
            transition(D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_GENERIC_READ);
            state = D3D12_RESOURCE_STATE_GENERIC_READ;
        }
        recorded_=true;
        input_.reset();
        return true;
    }

private:
    D3D12OrderedGeometry(std::shared_ptr<const D3D12GeometryCompute> kernel,
                         std::shared_ptr<const std::vector<uint8_t>> input,
                         D3D12GeometryCompute::Slice output,std::shared_ptr<const void> output_owner,
                         const D3D12GeometryCompute::Constants& constants,uint32_t groups):
        kernel_(std::move(kernel)),input_(std::move(input)),target_(output.resource),output_(output),
        output_owner_(std::move(output_owner)),constants_(constants),groups_(groups),
        queue_bytes_(sizeof(*this)+sizeof(*input_)+input_->capacity()) {}

    std::shared_ptr<const D3D12GeometryCompute> kernel_;
    std::shared_ptr<const std::vector<uint8_t>> input_;
    Microsoft::WRL::ComPtr<ID3D12Resource> target_;
    D3D12GeometryCompute::Slice output_;
    std::shared_ptr<const void> output_owner_;
    D3D12GeometryCompute::Constants constants_;
    uint32_t groups_;
    size_t queue_bytes_;
    bool recorded_=false;
};

} // namespace temp_recomp
