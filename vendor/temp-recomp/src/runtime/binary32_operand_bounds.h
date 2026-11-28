#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#include <emmintrin.h>
#endif

namespace temp_recomp {

// A bitwise finite-magnitude check for immutable binary32 input snapshots.
// Reading words as integers preserves MXCSR with signaling NaN, subnormal, and
// signed-zero inputs. The caller's arithmetic proof defines the limit and the
// exact locations that participate in that proof.
class Binary32MagnitudeLimit {
public:
    static std::optional<Binary32MagnitudeLimit> Make(uint32_t nonnegative_finite_bits) noexcept {
        if (nonnegative_finite_bits > 0x7f7fffffu) return std::nullopt;
        return Binary32MagnitudeLimit(nonnegative_finite_bits);
    }

    bool Contains(uint32_t bits) const noexcept {
        return (bits & 0x7fffffffu) <= max_;
    }

    // Check the first Words binary32 values in each strided row. The final
    // row needs no padding after those values.
    template<size_t Words>
    bool ContainsRowPrefixes(std::span<const uint8_t> bytes, size_t rows, size_t stride) const noexcept {
        static_assert(Words > 0 && Words <= 64);
        constexpr size_t width = Words * sizeof(uint32_t);
        if (!rows) return true;
        if (stride < width || bytes.size() < width || rows - 1 > (bytes.size() - width) / stride) return false;

        size_t row = 0;
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
        if constexpr (Words == 3) {
            if (stride >= sizeof(__m128i)) {
                const auto magnitude = _mm_set1_epi32(0x7fffffff);
                const auto maximum = _mm_set1_epi32(static_cast<int>(max_));
                // Leave at least one full prefix for the scalar tail so
                // every vector load stays within the checked span.
                for (; rows - row >= 5; row += 4) {
                    auto invalid = _mm_setzero_si128();
                    for (size_t n = 0; n < 4; ++n) {
                        const auto* first = bytes.data() + (row + n) * stride;
                        const auto words = _mm_loadu_si128(reinterpret_cast<const __m128i*>(first));
                        const auto bits = _mm_and_si128(words, magnitude);
                        invalid = _mm_or_si128(invalid, _mm_cmpgt_epi32(bits, maximum));
                    }
                    if (_mm_movemask_epi8(invalid) & 0xfff) return false;
                }
            }
        }
#endif
        for (; row < rows; ++row) {
            const auto* first = bytes.data() + row * stride;
            // Test the whole prefix with one branch. Integer values above the
            // bound include every infinity and every NaN representation.
            unsigned out_of_range = 0;
            for (size_t field = 0; field < Words; ++field) {
                uint32_t bits;
                std::memcpy(&bits, first + field * sizeof(bits), sizeof(bits));
                out_of_range |= !Contains(bits);
            }
            if (out_of_range) return false;
        }
        return true;
    }

private:
    explicit Binary32MagnitudeLimit(uint32_t max_bits) noexcept : max_(max_bits) {}
    uint32_t max_;
};

// Only valid given a separate proof that the omitted instructions cannot
// change the control bits or raise flags outside possible_status. Requiring
// every possibly raised bit at entry preserves sticky status without setting
// any flags on behalf of the original code.
inline bool HostSseStatusAlreadyCovered(uint32_t mxcsr, uint32_t control,
                                       uint32_t possible_status) noexcept {
    constexpr uint32_t status = 0x3fu;
    return !(possible_status & ~status) && (mxcsr & ~status) == control &&
           (mxcsr & possible_status) == possible_status;
}

} // namespace temp_recomp
