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

// Shared D3D12 array packing for images that share a backing allocation.
#pragma once

#include "d3d12_texture_array.h"
#include "../runtime/physical_allocation_lifetime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace temp_recomp {

class D3D12TextureArrayCohorts {
    struct Cohort {
        std::weak_ptr<const PhysicalAllocationLifetime> allocation;
        std::vector<std::weak_ptr<D3D12TextureArray>> arrays;
        std::uintptr_t address;
        uint64_t width;
        uint32_t height;
        uint16_t levels;
        uint8_t confirmed = 0;
        bool unavailable = false;
        bool growth_failed = false;

        bool Matches(const D3D12_RESOURCE_DESC& image,
                     const std::shared_ptr<const PhysicalAllocationLifetime>& owner) const noexcept {
            if (width != image.Width || height != image.Height || levels != image.MipLevels ||
                address != reinterpret_cast<std::uintptr_t>(owner.get()) || allocation.expired()) return false;
            // A matching live control block needs no extra strong reference.
            // Keep the existing pointer comparison for separately owned aliases.
            return (!allocation.owner_before(owner) && !owner.owner_before(allocation)) ||
                   allocation.lock() == owner;
        }
    };

    std::vector<Cohort> groups_;
    std::size_t recent_ = 0;

    Cohort& Find(const D3D12_RESOURCE_DESC& image,
                 const std::shared_ptr<const PhysicalAllocationLifetime>& allocation) {
        // Sequential uploads often share a shape and backing token. Prune
        // expired groups before searching or adding a different cohort.
        if (recent_ < groups_.size() && groups_[recent_].Matches(image, allocation))
            return groups_[recent_];

        std::erase_if(groups_, [](const auto& group) { return group.allocation.expired(); });
        for (std::size_t i = 0; i < groups_.size(); ++i) {
            if (groups_[i].Matches(image, allocation)) {
                recent_ = i;
                return groups_[i];
            }
        }

        auto& group = groups_.emplace_back(Cohort{allocation, {},
            reinterpret_cast<std::uintptr_t>(allocation.get()), image.Width, image.Height, image.MipLevels});
        recent_ = groups_.size() - 1;
        return group;
    }

public:
    // Serialized on the render thread for one device, as are the size cache
    // and decoder. The pool holds weak references to guest and GPU allocations.
    template<class PrepareDecoder>
    std::shared_ptr<D3D12TextureArray::Slice> Reserve(ID3D12Device& device, const D3D12_RESOURCE_DESC& image,
        const std::shared_ptr<const PhysicalAllocationLifetime>& allocation,
        D3D12TextureAllocationSizes& sizes, PrepareDecoder prepare_decoder) {
        if (!allocation || allocation->Released() ||
            sizes.Query(device, image).SizeInBytes < 2 * D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)
            return {};

        auto& group = Find(image, allocation);
        if (group.unavailable) return {};
        if (group.confirmed < 4) {
            ++group.confirmed;
            return {};
        }

        for (auto it = group.arrays.begin(); it != group.arrays.end();) {
            if (const auto array = it->lock()) {
                if (auto slice = array->Reserve()) return slice;
                ++it;
            } else {
                it = group.arrays.erase(it);
            }
        }

        if (!prepare_decoder()) return {};
        constexpr UINT base_slices = 4;
        UINT slices = base_slices;
        // Two fully occupied arrays demonstrate demand on this backing.
        // Limit wider allocations to small RGBA8 top levels and require a
        // driver-priced saving versus two ordinary arrays.
        if (!group.growth_failed && group.arrays.size() >= 2 && image.Width <= 128 && image.Height <= 128) {
            auto desc = image;
            desc.DepthOrArraySize = base_slices;
            const auto ordinary = sizes.Query(device, desc).SizeInBytes;
            desc.DepthOrArraySize *= 2;
            const auto wide = sizes.Query(device, desc).SizeInBytes;
            if (ordinary && ordinary < UINT64_MAX / 2 && wide >= ordinary && wide < 2 * ordinary)
                slices *= 2;
        }
        auto array = D3D12TextureArray::Create(device, image, slices, &sizes);
        if (!array && slices != base_slices) {
            group.growth_failed = true;
            array = D3D12TextureArray::Create(device, image, base_slices, &sizes);
        }
        if (!array) {
            group.unavailable = true;
            return {};
        }

        group.arrays.emplace_back(array);
        return array->Reserve();
    }
};

} // namespace temp_recomp

