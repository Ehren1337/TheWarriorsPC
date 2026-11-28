#pragma once

#include "d3d12_srv_table.h"
#include <array>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace temp_recomp {
class D3D12SrvSource;

// CPU source tables already copied to the current shader-visible heap.
// Invalidate before changing heaps or reusing descriptor slots.
class D3D12ExactSrvTable {
    struct Entry {
        std::array<std::byte, 4 * sizeof(D3D12_SHADER_RESOURCE_VIEW_DESC)> view_bytes{};
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 4> resources;
        std::array<D3D12SrvSource*, 4> owners{};
        uint32_t slot = 0;

        bool Matches(ID3D12Resource* const* inputs, D3D12SrvSource* const* sources,
                     const D3D12_SHADER_RESOURCE_VIEW_DESC* views) const noexcept {
            for (size_t i = 0; i < resources.size(); ++i) {
                if (resources[i].Get() != inputs[i] || owners[i] != sources[i]) return false;
            }
            return std::memcmp(views, view_bytes.data(), view_bytes.size()) == 0;
        }

        void Store(ID3D12Resource* const* inputs, D3D12SrvSource* const* sources,
                   const D3D12_SHADER_RESOURCE_VIEW_DESC* views, uint32_t new_slot) {
            std::memcpy(view_bytes.data(), views, view_bytes.size());
            for (size_t i = 0; i < resources.size(); ++i) {
                resources[i] = inputs[i];
                owners[i] = sources[i];
            }
            slot = new_slot;
        }
    };

    static constexpr size_t Capacity = 4;
    std::array<Entry, Capacity> entries_{};
    std::array<uint8_t, Capacity> recent_{0, 1, 2, 3};
    size_t count_ = 0;

    void Touch(size_t index) noexcept {
        const auto entry = recent_[index];
        for (; index != 0; --index) recent_[index] = recent_[index-1];
        recent_[0] = entry;
    }

public:
    void Invalidate() {
        for (size_t i = 0; i < count_; ++i) {
            for (auto& resource : entries_[i].resources) resource.Reset();
        }
        count_ = 0;
        recent_ = {0, 1, 2, 3};
    }

    template<class Create>
    D3D12SrvTable::Result GetOrCreate(ID3D12Resource* const* resources,
                                      D3D12SrvSource* const* owners,
                                      const D3D12_SHADER_RESOURCE_VIEW_DESC* views, Create create) {
        if (!resources || !owners || !views) throw std::invalid_argument("Missing exact SRV table inputs");
        for (size_t i = 0; i < count_; ++i) {
            const auto& entry = entries_[recent_[i]];
            if (entry.Matches(resources, owners, views)) {
                if (i) Touch(i);
                return {entry.slot, true};
            }
        }

        // Creation can rotate the heap and invalidate every existing slot.
        // Choose the replacement after creation so the entry belongs to
        // the heap whose native slot was actually published.
        const auto created = create();
        const size_t index = count_ < Capacity ? count_++ : Capacity - 1;
        entries_[recent_[index]].Store(resources, owners, views, created.slot);
        Touch(index);
        return created;
    }
};

} // namespace temp_recomp
