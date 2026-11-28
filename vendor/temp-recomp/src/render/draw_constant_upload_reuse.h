#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace temp_recomp {

// The renderer clears this single entry before recycling its upload storage.
// Compare CPU bytes so looking up a binding never reads mapped GPU upload memory.
template<std::size_t Capacity>
class DrawConstantUploadReuse {
    std::array<std::byte, Capacity> bytes_{};
    uint64_t address_ = 0;
    std::size_t size_ = 0;

public:
    uint64_t Find(std::span<const std::byte> input) const noexcept {
        if (!address_ || input.size() != size_) return 0;
        return std::memcmp(bytes_.data(), input.data(), size_) == 0 ? address_ : 0;
    }

    void Remember(std::span<const std::byte> input, uint64_t address) noexcept {
        if (!address || input.empty() || input.size() > Capacity) {
            Clear();
            return;
        }
        std::memcpy(bytes_.data(), input.data(), input.size());
        size_ = input.size();
        address_ = address;
    }

    void Clear() noexcept {
        address_ = 0;
    }
};

} // namespace temp_recomp
