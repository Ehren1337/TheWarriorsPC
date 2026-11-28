#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>

namespace temp_recomp {

// The original final digit iteration consumes these exact three words.
// Its normal continuation still performs all guest writes and normalization.
inline std::optional<std::array<uint32_t,3>> FoldDecimalPrefix(std::span<const uint8_t> digits) noexcept {
    if (digits.size()<2 || digits.size()>24 || digits.back()>9) return std::nullopt;
    const auto prefix=digits.first(digits.size()-1);
    const auto short_part=prefix.first(std::min<size_t>(19,prefix.size()));
    uint64_t low=0;
    for (uint8_t digit : short_part) {
        if (digit>9) return std::nullopt;
        low=low*10+digit;
    }

    uint32_t high=0;
    for (uint8_t digit : prefix.subspan(short_part.size())) {
        if (digit>9) return std::nullopt;
        const uint64_t bottom=uint64_t(uint32_t(low))*10+digit;
        const uint64_t middle=(low>>32)*10+(bottom>>32);
        low=(middle<<32)|uint32_t(bottom);
        high=high*10+uint32_t(middle>>32);
    }
    if (!low && !high && !digits.back()) return std::nullopt;
    return std::array{uint32_t(low),uint32_t(low>>32),high};
}

struct DecimalNormalizationPrefix {
    std::array<uint32_t, 3> words;
    uint32_t skipped_shifts;
};

// This step follows the original 16-bit shifts. Leave the last one-bit shift
// to the guest so its helper still produces the original registers and stack.
inline std::optional<DecimalNormalizationPrefix> FoldDecimalNormalization(
    const std::array<uint32_t, 3>& words) noexcept {
    const uint32_t high = words[2];
    if (high == 0 || high >= 0x4000) return std::nullopt;

    const uint32_t shift = std::countl_zero(high) - 17;
    const uint32_t carry_shift = 32 - shift;
    return DecimalNormalizationPrefix{{
        words[0] << shift,
        (words[1] << shift) | (words[0] >> carry_shift),
        (high << shift) | (words[1] >> carry_shift),
    }, shift};
}

// The CRT retains the five high columns of an 80-bit significand product.
// Compute the first four of those columns without introducing the carry that
// would come from the omitted low columns. The guest executes the last column.
inline std::array<uint16_t, 6> FoldDecimalProductColumns(
    const std::array<uint16_t, 5>& left, const std::array<uint16_t, 5>& right) noexcept {
    std::array<uint16_t, 6> words{};
    uint64_t carry = 0;
    for (size_t column = 0; column != 4; ++column) {
        uint64_t sum = carry;
        for (size_t i = column; i != left.size(); ++i)
            sum += uint32_t(left[i]) * uint32_t(right[4 + column - i]);
        words[column] = static_cast<uint16_t>(sum);
        carry = sum >> 16;
    }
    words[4] = static_cast<uint16_t>(carry);
    words[5] = static_cast<uint16_t>(carry >> 16);
    return words;
}

}
