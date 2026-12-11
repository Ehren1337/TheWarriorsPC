#pragma once

// The disc block policy comes from the project's XboxXBERecomp adapter.
// Retain the MIT notice in vendor/licenses/XboxXBERecomp/LICENSE.
#include <array>
#include <cstdint>
#include <span>

namespace temp_recomp::storage {

// A source identity represents one immutable backing lifetime. Borrowed bytes
// remain valid until this block is filled again or destroyed.
class ReadOnlyBlock {
public:
    static constexpr uint32_t kBytes = 4096;
    static constexpr uint32_t kSmallRead = 256;

    static bool CanBuffer(uint64_t position, uint32_t length) noexcept {
        return length && length <= kSmallRead && length <= kBytes - Offset(position);
    }

    std::span<const uint8_t> Borrow(uint64_t source, uint64_t position, uint32_t length) const noexcept {
        if (!source || source != source_ || BlockStart(position) != start_ || !CanBuffer(position, length))
            return {};
        return {data_.data() + Offset(position), length};
    }

    template<class Read>
    std::span<const uint8_t> Fill(uint64_t source, uint64_t position, uint32_t length, Read&& read) {
        if (!source || !CanBuffer(position, length))
            return {};
        source_ = 0;
        const uint64_t start = BlockStart(position);
        if (read(start, data_.data(), kBytes) != kBytes)
            return {};
        start_ = start;
        source_ = source;
        return {data_.data() + Offset(position), length};
    }

private:
    static uint32_t Offset(uint64_t position) noexcept { return uint32_t(position & (kBytes - 1)); }
    static uint64_t BlockStart(uint64_t position) noexcept { return position - Offset(position); }

    uint64_t source_ = 0;
    uint64_t start_ = 0;
    std::array<uint8_t, kBytes> data_;
};

} // namespace temp_recomp::storage
