#pragma once

#include "movie_wait_recognition.h"

namespace temp_recomp {

struct InflateTokensRoutine {
    static constexpr uint32_t first_symbol = 96;
    uint32_t masks;
    uint32_t bytes;
    uint32_t next_symbol_check;
    bool input_in_ebp;
};

// Match a complete fast decoder body, including loop exits and the stack
// contract at the first symbol. The absolute data operands can relocate.
inline std::optional<InflateTokensRoutine> RecognizeInflateTokensRoutine(const Analysis& analysis, uint32_t entry) {
    namespace decoded = movie_wait_detail;
    const decoded::Image image(analysis);
    const auto head = image.Code(entry, 3);
    if (head.size() != 3 || head[0] != 0x83 || head[1] != 0xec || head[2] != 0x14)
        return {};

    constexpr uint32_t older_size = 874, later_size = 908;
    auto code = image.Code(entry, older_size);
    const bool older = decoded::Match(code, older_size, {69, 84, 188, 237, 338, 423, 680, 784},
                                      0x2ee412545bee9a55ull);
    const uint32_t size = older ? older_size : later_size;
    if (!older) {
        code = image.Code(entry, size);
        if (!decoded::Match(code, size, {69, 84, 188, 237, 339, 425, 716, 817}, 0xaecd07b1e6303496ull))
            return {};
    }
    const uint32_t mask = decoded::Word(code, 69);
    const std::array<size_t, 5> masks = {84, 188, 237, older ? 338u : 339u, older ? 423u : 425u};
    for (size_t operand : masks)
        if (decoded::Word(code, operand) != mask) return {};
    const auto* section = analysis.img.SectionAt(mask);
    if (!section || uint64_t(mask) + 17 * 4 > uint64_t(section->va) + section->rsize)
        return {};
    for (uint32_t width = 0; width <= 16; ++width) {
        uint32_t value;
        if (!analysis.img.Read32(mask + width * 4, value) || value != (1u << width) - 1)
            return {};
    }
    for (size_t operand : {older ? 680u : 716u, older ? 784u : 817u}) {
        const auto* data = analysis.img.SectionAt(decoded::Word(code, operand));
        if (!data || (data->flags & xbe::kWritable)) return {};
    }
    if (!image.Body(entry, size) || !image.HasOnlyHeadEntry(entry, size)) return {};
    return InflateTokensRoutine{mask, size, older ? 565u : 608u, !older};
}

}
