#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>

namespace temp_recomp {

// Table entries borrow owners. The palette bytes disappear when the final
// live palette releases its backing, regardless of lookup-table lifetime.
template<class Palette>
class PalettePayloadLookup {
    struct Entry {
        std::weak_ptr<const Palette> owner;
        uint64_t key = 0;
    };
    std::array<Entry, 128> entries_;
public:
    std::shared_ptr<const Palette> Find(std::span<const uint32_t> colours, uint64_t key) const {
        if (colours.empty() || !colours.data()) return {};
        const auto& entry = entries_[key >> 57];
        if (entry.key != key) return {};
        auto owner = entry.owner.lock();
        if (!owner) return {};
        const auto view = owner->View();
        if (view.count != colours.size() ||
            std::memcmp(view.colours, colours.data(), colours.size_bytes()) != 0)
            return {};
        return owner;
    }

    void Remember(uint64_t key, const std::shared_ptr<const Palette>& owner) noexcept {
        entries_[key >> 57] = {owner, key};
    }
};

} // namespace temp_recomp
