// Candidate SDK-owned, single-plane unordered-access texture array storage.
#pragma once

#include "d3d12_texture_allocation_sizes.h"
#include "d3d12_image_decode.h"
#include "d3d12_resource_transitions.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>

namespace temp_recomp {

class D3D12TextureArray : public std::enable_shared_from_this<D3D12TextureArray> {
    static constexpr UINT MaxSlices = 16;
    static constexpr UINT MaxMips = 15;
    using Resource = Microsoft::WRL::ComPtr<ID3D12Resource>;

    D3D12_RESOURCE_DESC desc_;
    Resource resource_;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> decode_views_;
    D3D12_CPU_DESCRIPTOR_HANDLE decode_view_start_{};
    UINT decode_view_increment_ = 0;
    std::atomic<uint32_t> occupied_{0};

    D3D12TextureArray(D3D12_RESOURCE_DESC desc, Resource resource) noexcept
        : desc_(desc), resource_(std::move(resource)) {}

    void PrepareDecodeViews(ID3D12Device& device) {
        constexpr auto type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        const D3D12_DESCRIPTOR_HEAP_DESC desc{type, UINT(desc_.DepthOrArraySize) * desc_.MipLevels};
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
        if (FAILED(device.CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)))) return;
        const auto stride = device.GetDescriptorHandleIncrementSize(type);
        auto handle = heap->GetCPUDescriptorHandleForHeapStart();
        const D3D12ImageDecoder decoder(D3D12ImageDecodeTarget::ArraySlice);
        for (UINT slice = 0; slice < desc_.DepthOrArraySize; ++slice) {
            for (UINT mip = 0; mip < desc_.MipLevels; ++mip) {
                const auto view = decoder.DestinationView(desc_, mip, slice);
                if (!view) return;
                device.CreateUnorderedAccessView(resource_.Get(), nullptr, &*view, handle);
                handle.ptr += stride;
            }
        }
        decode_view_start_ = heap->GetCPUDescriptorHandleForHeapStart();
        decode_view_increment_ = stride;
        decode_views_ = std::move(heap);
    }

public:
    class Slice {
        friend class D3D12TextureArray;

        std::shared_ptr<D3D12TextureArray> array_;
        UINT index_ = 0;
        std::atomic<bool> reusable_{true};

        Slice(std::shared_ptr<D3D12TextureArray> array, UINT index) noexcept
            : array_(std::move(array)), index_(index) {}

        UINT FillTransitions(D3D12_RESOURCE_BARRIER* barriers,
                            D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) const noexcept {
            const UINT mips = array_->desc_.MipLevels;
            for (UINT mip = 0; mip < mips; ++mip) {
                barriers[mip] = D3D12ResourceTransitionBarrier(array_->resource_.Get(), before, after);
                barriers[mip].Transition.Subresource = index_ * mips + mip;
            }
            return mips;
        }
    public:
        Slice(const Slice&) = delete;
        Slice& operator=(const Slice&) = delete;

        ~Slice() {
            // A partially recorded upload may never have restored the sampled state.
            if (reusable_.load(std::memory_order_acquire))
                array_->occupied_.fetch_and(~(uint32_t{1} << index_), std::memory_order_release);
        }
        void Abandon() noexcept { reusable_.store(false, std::memory_order_release); }

        // The array owns these immutable CPU views and their target. The
        // recording still owns the shader-visible copy and its queue fence.
        bool CopyDecodeViews(ID3D12Device& device, UINT mips, D3D12_CPU_DESCRIPTOR_HANDLE destination) const noexcept {
            if (!array_->decode_views_ || mips != array_->desc_.MipLevels || !destination.ptr) return false;
            const auto offset = size_t(index_) * mips * array_->decode_view_increment_;
            const D3D12_CPU_DESCRIPTOR_HANDLE source{array_->decode_view_start_.ptr + offset};
            device.CopyDescriptorsSimple(mips, destination, source, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            return true;
        }

        UINT Index() const noexcept { return index_; }
        ID3D12Resource& ResourceForSlice() const noexcept { return *array_->resource_.Get(); }

        UINT Subresource(UINT mip) const {
            if (mip >= array_->desc_.MipLevels) throw std::out_of_range("Native array mip index");
            return index_ * array_->desc_.MipLevels + mip;
        }

        D3D12_SHADER_RESOURCE_VIEW_DESC SamplingView() const noexcept {
            D3D12_SHADER_RESOURCE_VIEW_DESC view{};
            view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
            view.Texture2DArray = {0, array_->desc_.MipLevels, index_, 1, 0, 0};
            return view;
        }

        // Normal records leave the slice sampled. The caller owns command-list
        // ordering and must retain the shared Slice through real GPU completion.
        void Transition(ID3D12GraphicsCommandList& list,
                        D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) const {
            if (before == after) return;
            std::array<D3D12_RESOURCE_BARRIER, MaxMips> barriers;
            const auto count = FillTransitions(barriers.data(), before, after);
            list.ResourceBarrier(count, barriers.data());
        }

        // The detached texture has the same mip layout as this slice and
        // starts in COPY_DEST. The caller retains both owners through the copy.
        HRESULT CreateDetachTarget(ID3D12Device& device, Resource& target) const {
            if (target) return E_INVALIDARG;
            auto desc = array_->resource_->GetDesc();
            desc.DepthOrArraySize = 1;
            const D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
            Resource created;
            const auto status = device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&created));
            if (FAILED(status)) return status;
            if (!created) return E_UNEXPECTED;
            target = std::move(created);
            return status;
        }

        // The source slice starts sampled. The destination comes from
        // CreateDetachTarget. Both are sampled after the recorded copy.
        void RecordDetach(ID3D12GraphicsCommandList& list, ID3D12Resource& target) const {
            constexpr auto sampled = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
            constexpr auto source = D3D12_RESOURCE_STATE_COPY_SOURCE;
            std::array<D3D12_RESOURCE_BARRIER, MaxMips + 1> barriers;
            const auto mips = FillTransitions(barriers.data(), sampled, source);
            list.ResourceBarrier(mips, barriers.data());

            D3D12_TEXTURE_COPY_LOCATION src{array_->resource_.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            D3D12_TEXTURE_COPY_LOCATION dst{&target, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            for (UINT mip = 0; mip < mips; ++mip) {
                src.SubresourceIndex = index_ * mips + mip;
                dst.SubresourceIndex = mip;
                list.CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            }

            FillTransitions(barriers.data(), source, sampled);
            barriers[mips] = D3D12ResourceTransitionBarrier(&target, D3D12_RESOURCE_STATE_COPY_DEST, sampled);
            list.ResourceBarrier(mips + 1, barriers.data());
        }
    };

    static std::shared_ptr<D3D12TextureArray> Create(ID3D12Device& device, D3D12_RESOURCE_DESC image, UINT slices,
                                                    D3D12TextureAllocationSizes* sizes = nullptr,
                                                    bool prepare_decode_views = false) {
        if (image.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || image.Alignment ||
            !image.Width || !image.Height || image.DepthOrArraySize != 1 ||
            !image.MipLevels || image.MipLevels > MaxMips || image.SampleDesc.Count != 1 ||
            image.SampleDesc.Quality || image.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS ||
            image.Layout != D3D12_TEXTURE_LAYOUT_UNKNOWN ||
            image.Flags != D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS ||
            slices < 2 || slices > MaxSlices)
            return {};

        const auto query = [&] {
            return sizes ? sizes->Query(device, image) : device.GetResourceAllocationInfo(0, 1, &image);
        };
        const auto single = query();
        if (!single.SizeInBytes || single.SizeInBytes >= UINT64_MAX / slices) return {};
        image.DepthOrArraySize = static_cast<UINT16>(slices);
        const auto group = query();
        if (!group.SizeInBytes || group.SizeInBytes >= single.SizeInBytes * slices) return {};

        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        Resource resource;
        if (FAILED(device.CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &image,
                D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&resource))))
            return {};
        auto array = std::shared_ptr<D3D12TextureArray>(new D3D12TextureArray(image, std::move(resource)));
        if (prepare_decode_views) array->PrepareDecodeViews(device);
        return array;
    }

    // Each caller-visible lease owns its slice. Other slices and the texture
    // ComPtr alone never count as ownership of the leased slot.
    std::shared_ptr<Slice> Reserve() {
        const uint32_t mask = (uint32_t{1} << desc_.DepthOrArraySize) - 1;
        auto occupied = occupied_.load(std::memory_order_acquire);
        for (;;) {
            const auto free = mask & ~occupied;
            if (!free) return {};
            const auto slice = static_cast<UINT>(std::countr_zero(free));
            if (!occupied_.compare_exchange_weak(occupied, occupied | (uint32_t{1} << slice),
                    std::memory_order_acq_rel, std::memory_order_acquire))
                continue;
            std::unique_ptr<Slice> owner;
            try {
                owner.reset(new Slice(shared_from_this(), slice));
            } catch (...) {
                occupied_.fetch_and(~(uint32_t{1} << slice), std::memory_order_release);
                throw;
            }
            // The uniquely owned Slice releases the bit if its shared
            // control block cannot be allocated.
            return std::shared_ptr<Slice>(std::move(owner));
        }
    }
};

} // namespace temp_recomp

