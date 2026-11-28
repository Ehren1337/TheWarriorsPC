// Scalar byte reads preserve guest wrapping and do not read beyond the terminator.
#pragma once
#include <array>
#include <cstdint>
namespace temp_recomp {
struct AsciiCaseCompareResult { int32_t value;uint8_t cl; };
inline AsciiCaseCompareResult CompareGuestAsciiCase(const volatile uint8_t* base,
    uint32_t first,uint32_t second,uint8_t cl) {
    static constexpr auto fold = [] {
        std::array<uint8_t, 256> result{};
        for (uint32_t ch = 0; ch < result.size(); ++ch)
            result[ch] = static_cast<uint8_t>(ch >= 'A' && ch <= 'Z' ? ch + 32 : ch);
        return result;
    }();

    // Most comparisons can decide from the first pair. Read in the original
    // order and only visit the next pair if the folded bytes still match.
    const uint8_t first_b = base[second];
    const uint8_t first_a = base[first];
    if (first_a != first_b) {
        const uint8_t folded_a = fold[first_a], folded_b = fold[first_b];
        cl = uint8_t(folded_a - first_a);
        if (folded_a != folded_b) return {folded_a < folded_b ? -1 : 1, cl};
    } else if (!first_b) {
        return {0, cl};
    }

    ++first;
    ++second;
    for(;;) {
        // The recognized routine reads the second argument before the first.
        const uint8_t b=base[second++];
        const uint8_t a=base[first++];
        if(a==b) {if(!b)return {0,cl};continue;}
        const uint8_t mask_b=uint8_t(b-'A')<26?32:0;
        cl=uint8_t(a-'A')<26?32:0;
        const uint8_t folded_a=uint8_t(a+cl),folded_b=uint8_t(b+mask_b);
        if(folded_a!=folded_b)return {folded_a<folded_b?-1:1,cl};
    }
}
}
