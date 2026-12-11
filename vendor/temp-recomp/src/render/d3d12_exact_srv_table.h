#pragma once

#include "d3d12_srv_table.h"
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <memory>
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

    struct Set {
        std::array<Entry, 4> entries{};
        std::array<uint8_t, 4> recent{0, 1, 2, 3};
        size_t count = 0;

        void Touch(size_t index) noexcept {
            const auto entry = recent[index];
            for (; index != 0; --index) recent[index] = recent[index - 1];
            recent[0] = entry;
        }

        void Invalidate() {
            for (size_t i = 0; i < count; ++i)
                for (auto& resource : entries[i].resources) resource.Reset();
            count = 0;
            recent = {0, 1, 2, 3};
        }
    };

    using History = std::array<Set, 64>;
    Set recent_;
    std::unique_ptr<History> history_;
    const Entry* last_ = nullptr;

    static size_t HashSet(ID3D12Resource* const* resources) noexcept {
        // Aligned pointers have little entropy in their low bits. Rotate the
        // four stages independently and fold the high bits down to the index.
        const auto address = [&](unsigned i) { return uint64_t(reinterpret_cast<uintptr_t>(resources[i])); };
        const auto key = address(0) ^ std::rotl(address(1), 13) ^
            std::rotl(address(2), 29) ^ std::rotl(address(3), 47);
        return ((key >> 4) ^ (key >> 13) ^ (key >> 23)) & (std::tuple_size_v<History> - 1);
    }

public:
    explicit D3D12ExactSrvTable(bool indexed = false)
        : history_(indexed ? std::make_unique<History>() : nullptr) {}

    void Invalidate() {
        last_ = nullptr;
        if (history_) {
            for (auto& set : *history_) set.Invalidate();
        } else recent_.Invalidate();
    }

    template<class Create>
    D3D12SrvTable::Result GetOrCreate(ID3D12Resource* const* resources,
                                      D3D12SrvSource* const* owners,
                                      const D3D12_SHADER_RESOURCE_VIEW_DESC* views, Create create) {
        if (!resources || !owners || !views) throw std::invalid_argument("Missing exact SRV table inputs");
        if (last_ && last_->Matches(resources, owners, views)) return {last_->slot, true};
        auto& set = history_ ? (*history_)[HashSet(resources)] : recent_;
        for (size_t i = 0; i < set.count; ++i) {
            const auto& entry = set.entries[set.recent[i]];
            if (&entry == last_) continue;
            if (entry.Matches(resources, owners, views)) {
                if (i) set.Touch(i);
                if (history_) last_ = &entry;
                return {entry.slot, true};
            }
        }

        // Creation can rotate the heap and invalidate every existing slot.
        // Choose the replacement after creation so the entry belongs to
        // the heap whose native slot was actually published.
        const auto created = create();
        const auto capacity = set.entries.size();
        const auto index = set.count < capacity ? set.count++ : capacity - 1;
        auto& entry = set.entries[set.recent[index]];
        entry.Store(resources, owners, views, created.slot);
        set.Touch(index);
        if (history_) last_ = &entry;
        return created;
    }
};

} // namespace temp_recomp
