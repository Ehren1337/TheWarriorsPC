#pragma once

#include "packed_palette_decode.h"
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>

namespace temp_recomp {

// Borrow addresses from the current command list's existing upload owners.
// Callers publish only complete uploads and reset on command-list begin.
class CommandPaletteUploads {
    static constexpr unsigned Slots = 16;
    static constexpr std::size_t PaletteBytes = 256 * sizeof(uint32_t);
    struct Entry {
        std::weak_ptr<const uint32_t> colors;
        uint64_t hash = 0;
        uint64_t raw = 0, compact = 0;
        uint32_t encoding = 0;
        std::optional<PaletteChannels> layout;
        bool classified = false;
    };
    std::array<Entry, Slots> entries_{};
    uint32_t live_ = 0;

    static unsigned Slot(uint64_t hash) noexcept {
        return static_cast<unsigned>((hash ^ (hash >> 21) ^ (hash >> 43)) & (Slots - 1));
    }

    static bool Matches(const Entry& entry, uint64_t hash, const uint32_t* colors) noexcept {
        if (entry.hash != hash) return false;
        const auto previous = entry.colors.lock();
        return previous && (previous.get() == colors || !std::memcmp(previous.get(), colors, PaletteBytes));
    }

    template<class Palette>
    Entry& Get(uint64_t hash, const std::shared_ptr<Palette>& owner, const uint32_t* colors) noexcept {
        const auto slot = Slot(hash);
        auto& entry = entries_[slot];
        if (!Matches(entry, hash, colors)) {
            entry = {};
            entry.colors = std::shared_ptr<const uint32_t>(owner, colors);
            entry.hash = hash;
            live_ |= 1u << slot;
        }
        return entry;
    }

public:
    uint64_t Find(uint64_t hash, const uint32_t* colors, uint32_t encoding = 0) const noexcept {
        const auto& entry = entries_[Slot(hash)];
        const auto address = encoding ? (entry.encoding == encoding ? entry.compact : 0) : entry.raw;
        return address && Matches(entry, hash, colors) ? address : 0;
    }

    template<class Palette>
    std::optional<PaletteChannels> Layout(uint64_t hash, const std::shared_ptr<Palette>& owner,
                                          const uint32_t* colors) {
        auto& entry = Get(hash, owner, colors);
        if (!entry.classified) {
            entry.layout = FindPaletteChannels({colors, 256});
            entry.classified = true;
        }
        return entry.layout;
    }

    template<class Palette>
    void Remember(uint64_t hash, const std::shared_ptr<Palette>& owner,
                  const uint32_t* colors, uint64_t address, uint32_t encoding = 0) noexcept {
        auto& entry = Get(hash, owner, colors);
        if (encoding) {
            entry.encoding = encoding;
            entry.compact = address;
        } else entry.raw = address;
    }

    void Reset() noexcept {
        for (; live_; live_ &= live_ - 1) entries_[std::countr_zero(live_)] = {};
    }
};

} // namespace temp_recomp
