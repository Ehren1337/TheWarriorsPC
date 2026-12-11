#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <clocale>
#include <cstddef>
#include <cstdint>
#include <bit>
#if defined(__x86_64__) || defined(_M_X64)
#include <emmintrin.h>
#endif
#include <cstring>
#include <string_view>

namespace temp_recomp::storage {

inline bool UsesDiscAsciiCollation() {
    const char* locale = std::setlocale(LC_CTYPE, nullptr);
    return locale && std::strcmp(locale, "C") == 0;
}

constexpr unsigned DiscAsciiUpper(uint8_t value) noexcept {
    return value >= 'a' && value <= 'z' ? value - ('a' - 'A') : value;
}

template<bool Ascii>
int CompareDiscNames(std::string_view left, std::string_view right) {
    const auto upper = [](uint8_t value) {
        if constexpr (Ascii) return DiscAsciiUpper(value);
        else return static_cast<unsigned>(std::toupper(value));
    };
    const std::size_t common = std::min(left.size(), right.size());
    std::size_t pos = 0;
#if defined(__x86_64__) || defined(_M_X64)
    if constexpr (Ascii) {
        const auto uppercase = [](__m128i bytes) {
            // Signed comparisons exclude bytes above 127 from the ASCII range.
            const auto above = _mm_cmpgt_epi8(bytes, _mm_set1_epi8('a' - 1));
            const auto below = _mm_cmpgt_epi8(_mm_set1_epi8('z' + 1), bytes);
            return _mm_sub_epi8(bytes, _mm_and_si128(_mm_and_si128(above, below), _mm_set1_epi8(32)));
        };
        while (common - pos >= 8) {
            uint64_t a, b;
            std::memcpy(&a, left.data() + pos, sizeof(a));
            std::memcpy(&b, right.data() + pos, sizeof(b));
            if (a != b) {
                const auto x = uppercase(_mm_cvtsi64_si128(static_cast<int64_t>(a)));
                const auto y = uppercase(_mm_cvtsi64_si128(static_cast<int64_t>(b)));
                const auto unequal = unsigned(~_mm_movemask_epi8(_mm_cmpeq_epi8(x, y))) & 255;
                if (unequal) {
                    pos += std::countr_zero(unequal);
                    return upper(left[pos]) < upper(right[pos]) ? -1 : 1;
                }
            }
            pos += 8;
        }
    }
#endif
    for (; pos < common; ++pos) {
        if (left[pos] == right[pos]) continue;
        const unsigned a = upper(left[pos]), b = upper(right[pos]);
        if (a != b) return a < b ? -1 : 1;
    }
    if (left.size() == right.size()) return 0;
    return left.size() < right.size() ? -1 : 1;
}

// A parser with MaxDirectoryDepth can still have a terminal child at
// depth MaxDirectoryDepth+1. Reserve a slot for that child and for the root.
template<class Entry, std::size_t MaxDirectoryDepth>
class DiscPath {
    std::array<const Entry*, MaxDirectoryDepth + 2> path_;
    std::size_t used_ = 1;
    bool ascii_ordered_;

public:
    DiscPath(const Entry& root, bool ascii_ordered) : ascii_ordered_(ascii_ordered) {
        path_[0] = &root;
    }
    const Entry* Current() const { return path_[used_ - 1]; }

    bool Step(std::string_view part) {
        if (part.empty() || part == ".") return true;
        if (part == "..") {
            if (used_ > 1) --used_;
            return true;
        }
        const auto siblings = Current()->Children();
        auto entry = siblings.end();
        if (ascii_ordered_) {
            entry = std::lower_bound(siblings.begin(), siblings.end(), part,
                [](const Entry& left, std::string_view right) { return CompareDiscNames<true>(left.name, right) < 0; });
            if (entry == siblings.end() || CompareDiscNames<true>(entry->name, part) != 0) return false;
        } else {
            // A different host locale can alter both ordering and equality.
            // Preserve the original linear search and first equal entry.
            entry = std::find_if(siblings.begin(), siblings.end(), [&](const Entry& candidate) {
                return candidate.name.size() == part.size() && CompareDiscNames<false>(candidate.name, part) == 0;
            });
            if (entry == siblings.end()) return false;
        }
        if (used_ == path_.size()) return false;
        path_[used_++] = &*entry;
        return true;
    }
};

} // namespace temp_recomp::storage
