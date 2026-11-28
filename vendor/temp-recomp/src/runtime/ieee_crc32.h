#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>

namespace temp_recomp {

inline constexpr auto IeeeCrcTables = [] {
    std::array<std::array<uint32_t, 256>, 4> tables{};
    for (uint32_t value = 0; value < 256; ++value) {
        uint32_t remainder = value;
        for (unsigned bit = 0; bit < 8; ++bit)
            remainder = (remainder >> 1) ^ ((remainder & 1) ? 0xedb88320u : 0u);
        tables[0][value] = remainder;
    }
    for (size_t row = 1; row < tables.size(); ++row) {
        for (size_t byte = 0; byte < tables[row].size(); ++byte) {
            const uint32_t remainder = tables[row - 1][byte];
            tables[row][byte] = (remainder >> 8) ^ tables[0][static_cast<uint8_t>(remainder)];
        }
    }
    return tables;
}();

inline uint32_t IeeeCrcByte(uint32_t remainder, uint8_t value) noexcept {
    return (remainder >> 8) ^ IeeeCrcTables[0][static_cast<uint8_t>(remainder ^ value)];
}

// Uncomplemented remainder. A caller can extend it over any later span.
inline uint32_t IeeeCrc32Update(uint32_t remainder, std::span<const uint8_t> input) noexcept {
    while (input.size() >= 4) {
        uint32_t word = 0;
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(&word, input.data(), sizeof word);
        } else {
            word = uint32_t(input[0]) | uint32_t(input[1]) << 8 |
                   uint32_t(input[2]) << 16 | uint32_t(input[3]) << 24;
        }
        word ^= remainder;
        remainder = IeeeCrcTables[3][static_cast<uint8_t>(word)] ^
                    IeeeCrcTables[2][static_cast<uint8_t>(word >> 8)] ^
                    IeeeCrcTables[1][static_cast<uint8_t>(word >> 16)] ^
                    IeeeCrcTables[0][word >> 24];
        input = input.subspan(4);
    }
    for (const auto byte : input) remainder = IeeeCrcByte(remainder, byte);
    return remainder;
}

}  // namespace temp_recomp
