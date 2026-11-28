#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

namespace temp_recomp {

// Bounded plain decimal with an explicit period policy. Other forms still
// need the original locale, consumption and range handling.
inline std::optional<uint64_t> ParsePlainDecimal64(std::string_view token) noexcept {
    constexpr std::array<uint64_t, 10> PowersOfTen{
        1, 10, 100, 1'000, 10'000, 100'000, 1'000'000, 10'000'000, 100'000'000, 1'000'000'000};
    if (token.empty() || token.size() > 17) return std::nullopt;
    uint64_t sign = 0;
    if (token.front() == '-' || token.front() == '+') {
        sign = uint64_t(token.front() == '-') << 63;
        token.remove_prefix(1);
    }
    // One leading digit, a period, then six digits. The full eight-byte
    // load is admitted by the length check, including for a page-end token.
    if (token.size() == 8) {
        uint64_t bytes;
        std::memcpy(&bytes, token.data(), sizeof(bytes));
        const uint64_t digits = bytes & 0x0F0F0F0F0F0F000Full;
        if ((bytes & 0xF0F0F0F0F0F0FFF0ull) == 0x3030303030302E30ull &&
            ((digits + 0x7676767676760076ull) & 0x8080808080800080ull) == 0) {
            constexpr uint64_t denominator = 1'000'000;
            const uint64_t suffix = digits >> 16;
            const uint64_t pairs = (suffix & 0x00FF00FF00FFull) * 10 +
                                   ((suffix >> 8) & 0x00FF00FF00FFull);
            const uint64_t numerator = (digits & 15) * denominator +
                (pairs & 255) * 10'000 + ((pairs >> 16) & 255) * 100 + (pairs >> 32);
            if (!numerator) return sign;
            const unsigned leading = unsigned(std::countl_zero(numerator));
            const uint64_t normalized = numerator << leading;
            constexpr unsigned denominator_exponent = unsigned(std::bit_width(denominator) - 1);
            const unsigned below = normalized < (denominator << (63 - denominator_exponent));
            // Move from the numerator's top bit at 63 to a quotient with
            // its leading bit at 52 after dividing by the fixed denominator.
            const unsigned shift = 52 + denominator_exponent - 63 + below;
            uint64_t low = normalized << shift;
            uint64_t high = normalized >> (64 - shift);
            __asm__("divq %[denominator]" : "+a"(low), "+d"(high) : [denominator] "r"(denominator) : "cc");
            const uint64_t complement = denominator - high;
            low += high > complement || (high == complement && (low & 1));
            const unsigned exponent_bias = 1022 + 63 - denominator_exponent - leading - below;
            return sign | ((uint64_t(exponent_bias) << 52) + low);
        }
    }
    uint64_t coefficient = 0;
    unsigned digits = 0, fraction = 0;
    bool point = false;
    for (const unsigned char c : token) {
        if (c == '.' && !point) {
            point = true;
            continue;
        }
        if (unsigned(c - '0') > 9 || ++digits > 15) return std::nullopt;
        fraction += point;
        coefficient = coefficient * 10 + (c - '0');
    }
    if (digits == 0 || fraction >= PowersOfTen.size()) return std::nullopt;
    if (coefficient == 0) return sign;

    const uint64_t denominator = PowersOfTen[fraction];
    int exponent = int(std::bit_width(coefficient)) - int(std::bit_width(denominator));
    const bool below = exponent >= 0 ? coefficient < (denominator << exponent) :
        (coefficient << -exponent) < denominator;
    exponent -= below;
    const unsigned scale = unsigned(52 - exponent);
    // The quotient is a normalized 53-bit significand. The 128-bit dividend
    // is less than 2^53 * 10^9, so unsigned divq cannot overflow.
    uint64_t low = scale < 64 ? coefficient << scale : 0;
    uint64_t high = scale < 64 ? coefficient >> (64 - scale) : coefficient << (scale - 64);
    __asm__("divq %[denominator]" : "+a"(low), "+d"(high) : [denominator] "r"(denominator) : "cc");
    const uint64_t complement = denominator - high;
    low += high > complement || (high == complement && (low & 1));
    // Adding the significand carries naturally into the exponent at rollover.
    return sign | ((uint64_t(exponent + 1022) << 52) + low);
}

}  // namespace temp_recomp

