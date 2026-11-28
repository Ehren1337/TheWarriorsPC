#pragma once

#include "d3d12_decoded_texture_slots.h"
#include "d3d12_encoded_texture_page.h"
#include "d3d12_packed_palette_mip_chain.h"
#include "../runtime/native_host_worker.h"

#include <atomic>
#include <cstddef>
#include <cstring>
#include <memory>
#include <vector>

namespace temp_recomp {

// Prepares independent D3D12 owners only. The render thread still owns source
// reads, command recording, publication and fence tracking.
class D3D12PalettePreparation {
public:
    static constexpr size_t SlotCount = 8;
    using Slice = D3D12TextureArray::Slice;

    struct Resources {
        explicit Resources(PackedPaletteMipLayout layout) : chain(layout) {}
        D3D12PackedPaletteMipChain chain;
        std::array<std::shared_ptr<Slice>, SlotCount> slots;
        std::shared_ptr<D3D12EncodedTexturePage> page;
    };

    struct Outcome {
        bool finished = false;
        std::unique_ptr<Resources> resources;
    };

    bool Start(ID3D12Device& device, D3D12_RESOURCE_DESC shape, PackedPaletteMipLayout layout,
               D3D12_SHADER_BYTECODE shader, uint64_t page_capacity, size_t limit = SlotCount) {
        if (publication_ || !shader.pShaderBytecode || !shader.BytecodeLength || !page_capacity ||
            (limit != 2 && limit != SlotCount))
            return false;

        try {
            auto publication = std::make_shared<Publication>();
            std::vector<std::byte> code(shader.BytecodeLength);
            std::memcpy(code.data(), shader.pShaderBytecode, code.size());
            worker_.Start([dev = Microsoft::WRL::ComPtr<ID3D12Device>(&device), publication, shape,
                           layout, capacity = page_capacity, limit, code = std::move(code)](std::stop_token stop) {
                try {
                    publication->resources = Prepare(*dev.Get(), shape, layout,
                                                      {code.data(), code.size()}, capacity, limit, stop);
                } catch (...) {
                    // This path is optional. The renderer still creates the
                    // real ordinary texture when native preparation fails.
                }
                publication->finished.store(true, std::memory_order_release);
            });
            publication_ = std::move(publication);
            return true;
        } catch (...) {
            return false;
        }
    }

    Outcome TryTake() noexcept {
        if (!publication_ || !publication_->finished.load(std::memory_order_acquire))
            return {};
        return {true, std::move(publication_->resources)};
    }

private:
    struct Publication {
        std::atomic<bool> finished{false};
        std::unique_ptr<Resources> resources;
    };

    static bool Reserve(ID3D12Device& device, const D3D12_RESOURCE_DESC& shape,
                        D3D12TextureAllocationSizes& sizes, size_t group, size_t limit,
                        std::array<std::shared_ptr<Slice>, SlotCount>& result, std::stop_token stop) {
        std::array<std::shared_ptr<Slice>, SlotCount> slots;
        for (size_t start = 0; start < limit; start += group) {
            if (stop.stop_requested()) return false;
            const auto array = D3D12TextureArray::Create(device, shape, static_cast<UINT>(group), &sizes, true);
            if (!array) return false;
            for (size_t i = start; i < start + group; ++i) {
                slots[i] = array->Reserve();
                if (!slots[i]) return false;
            }
        }
        result = std::move(slots);
        return true;
    }

    static std::unique_ptr<Resources> Prepare(ID3D12Device& device, const D3D12_RESOURCE_DESC& shape,
        PackedPaletteMipLayout layout, D3D12_SHADER_BYTECODE shader,
        uint64_t page_capacity, size_t limit, std::stop_token stop) {
        if (stop.stop_requested()) return {};
        auto resources = std::make_unique<Resources>(layout);
        if (FAILED(resources->chain.Initialize(device, shader))) return {};
        D3D12TextureAllocationSizes sizes;
        constexpr size_t fallback_group = 4;
        static_assert(SlotCount % fallback_group == 0);
        if (!Reserve(device, shape, sizes, limit, limit, resources->slots, stop) &&
            (limit != SlotCount || !Reserve(device, shape, sizes, fallback_group, limit, resources->slots, stop)))
            return {};
        if (stop.stop_requested()) return {};
        resources->page = std::make_shared<D3D12EncodedTexturePage>();
        if (FAILED(resources->page->Initialize(device, page_capacity))) return {};
        return resources;
    }

    std::shared_ptr<Publication> publication_;
    // Destruction joins before the publication owner and device can disappear.
    NativeHostWorker worker_;
};

} // namespace temp_recomp
