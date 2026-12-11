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
    using Wide = unsigned __int128;
    constexpr unsigned reciprocal_precision = 77;
    struct Divisor {
        Wide reciprocal;
        uint64_t denominator;
        int exponent;
    };
    static constexpr auto divisors = [] {
        std::array<Divisor, 10> values{};
        uint64_t denominator = 1;
        for (unsigned i = 1; i < values.size(); ++i) {
            denominator *= 10;
            const int exponent = int(std::bit_width(denominator)) - 1;
            values[i] = {((Wide(1) << (reciprocal_precision + exponent)) + denominator - 1) / denominator,
                         denominator, exponent};
        }
        return values;
    }();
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
            // The fixed-point reciprocal overestimates the normalized
            // quotient by less than 2^(73 - 88). After cancelling powers of
            // two, its denominator divides 15625, so its distance from any
            // rounding midpoint is at least 1/(2 * 15625), a larger bound.
            constexpr unsigned reciprocal_bits = 88;
            using Wide = unsigned __int128;
            constexpr Wide reciprocal = ((Wide(1) << reciprocal_bits) + denominator - 1) / denominator;
            // Form the product before the left shift used for normalization.
            // Keep one additional quotient bit for rounding to nearest.
            const unsigned right = reciprocal_bits - 1 - leading - shift;
            const uint64_t with_round_bit = uint64_t((Wide(numerator) * reciprocal) >> right);
            const uint64_t low = (with_round_bit + 1) >> 1;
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
    if (digits == 0 || fraction >= divisors.size()) return std::nullopt;
    if (coefficient == 0) return sign;

    // A coefficient of at most fifteen digits is exactly representable as binary64.
    if (!fraction) return sign | std::bit_cast<uint64_t>(static_cast<double>(static_cast<int64_t>(coefficient)));

    const auto& divisor = divisors[fraction];
    const uint64_t denominator = divisor.denominator;
    int exponent = int(std::bit_width(coefficient)) - 1 - divisor.exponent;
    const bool below = exponent >= 0 ? coefficient < (denominator << exponent) :
        (coefficient << -exponent) < denominator;
    exponent -= below;
    const unsigned scale = unsigned(52 - exponent);

    // The product fits in 127 bits: the coefficient has at most 50 bits
    // and each nontrivial reciprocal has at most 77. The scaled numerator
    // cancels every power of two in the divisor, so twice the exact
    // quotient has denominator at most 5^9. The upward approximation
    // adds less than 2^-22 to that doubled quotient, below 1 / 5^9.
    // Its integer part is exact and a half-way significand is impossible.
    const unsigned right = reciprocal_precision + divisor.exponent - 1 - scale;
    const uint64_t with_round_bit = uint64_t((Wide(coefficient) * divisor.reciprocal) >> right);
    const uint64_t low = (with_round_bit + 1) >> 1;
    // Adding the significand carries naturally into the exponent at rollover.
    return sign | ((uint64_t(exponent + 1022) << 52) + low);
}

}  // namespace temp_recomp

