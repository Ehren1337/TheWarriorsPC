#pragma once

#include "plain_decimal_recognition.h"

namespace temp_recomp {

struct ResidentDecimalPair {
    uint32_t pair, scalar, lexer, decimal, refill;
    uint32_t comment;
    std::vector<uint32_t> vtables;
};

namespace resident_decimal_detail {

inline bool LexerBody(const Analysis& analysis, const movie_wait_detail::Image& image,
                      uint32_t start, uint32_t size) {
    // The lexer jumps over an alignment instruction. The generated wrapper
    // for that gap, if present, remains independent of pair recognition.
    constexpr uint32_t padding_offset = 0x16d, padding_size = 3;
    const uint32_t padding = start + padding_offset;
    const uint32_t resume = padding + padding_size;
    const uint32_t end = start + size;
    const auto* jump = analysis.InsnAt(padding - 2);
    if (!analysis.functions.contains(start) || !jump || jump->flow != Flow::Jmp ||
        jump->len != 2 || jump->target != resume ||
        !image.CleanSpan(start, padding_offset, true) ||
        analysis.cfg.functions.contains(padding) ||
        !image.CleanSpan(padding, padding_size, true) ||
        !image.CleanSpan(resume, end - resume, false) || !image.HasOnlyHeadEntry(start, size))
        return false;

    uint32_t next = start;
    for (const uint32_t at : analysis.Body(start)) {
        if (next == padding) next = resume;
        const uint32_t limit = next < padding ? padding : end;
        const auto* insn = analysis.InsnAt(at);
        if (at != next || at >= limit || !insn || !insn->len || insn->len > limit - at ||
            insn->flow == Flow::Invalid)
            return false;
        next += insn->len;
    }
    return next == end;
}

}  // namespace resident_decimal_detail

inline std::optional<ResidentDecimalPair> FindResidentDecimalPair(const Analysis& analysis) {
    if (analysis.cfg.native_local_x87 || analysis.cfg.native_x87_arithmetic) return {};
    namespace decoded = movie_wait_detail;
    const decoded::Image image(analysis);
    constexpr uint32_t pair_size = 30, scalar_size = 68, lexer_size = 622;
    uint32_t pair = 0;
    std::optional<ResidentDecimalPair> plan;
    for (const uint32_t entry : analysis.functions) {
        if (analysis.speculative_gap_entries.contains(entry)) continue;
        if (decoded::Match(image.Code(entry, pair_size), pair_size, {}, 0xc566561c6b292dd1ull) &&
            image.Body(entry, pair_size) && image.HasOnlyHeadEntry(entry, pair_size)) {
            if (pair) return {};
            pair = entry;
        }
        const auto scalar = image.Code(entry, scalar_size);
        if (!decoded::Match(scalar, scalar_size, {13, 43, 57}, 0x5b96e378d3adc87dull) ||
            !image.Body(entry, scalar_size) || !image.HasOnlyHeadEntry(entry, scalar_size))
            continue;
        const auto lexer = decoded::Relative(scalar, entry, 13);
        const auto decimal = decoded::Relative(scalar, entry, 57);
        uint32_t zero;
        if (!image.CallAt(entry + 12, lexer) || !image.CallAt(entry + 56, decimal) ||
            !analysis.img.Read32(decoded::Word(scalar, 43), zero) || zero ||
            !RecognizePlainDecimalCall(analysis, decimal))
            continue;
        const auto body = image.Code(lexer, lexer_size);
        if (!decoded::Match(body, lexer_size, {98, 146, 234, 264, 353, 369, 467, 493, 577},
                            0x3995bf61a718209dull) ||
            !resident_decimal_detail::LexerBody(analysis, image, lexer, lexer_size))
            continue;
        const auto comment = decoded::Word(body, 353);
        if (comment != decoded::Word(body, 493) || !image.WritableWord(comment)) continue;
        const auto refill = decoded::Relative(body, lexer, 98);
        const auto quoted = decoded::Relative(body, lexer, 146);
        constexpr std::array refill_operands{98u, 234u, 467u, 577u};
        if (!std::all_of(refill_operands.begin(), refill_operands.end(),
                         [&](uint32_t offset) { return image.CallAt(lexer + offset - 1, refill); }) ||
            !image.CallAt(lexer + 145, quoted) || !image.CallAt(lexer + 263, quoted) ||
            !image.CallAt(lexer + 368, decoded::Relative(body, lexer, 369)))
            continue;
        if (plan) return {};
        plan = ResidentDecimalPair{0, entry, lexer, decimal, refill, comment, {}};
    }
    if (!pair || !plan) return {};

    // The linker can leave identical copies of a read-only vtable. Record
    // each location so the runtime can require a recognized live address.
    decoded::Bytes methods;
    for (const auto& section : analysis.img.sections) {
        constexpr uint32_t table_size = 28;
        const auto bytes = std::min(section.rsize, section.vsize);
        if ((section.flags & xbe::kWritable) || (section.va & 3) || bytes < table_size ||
            uint64_t(section.raw) + bytes > analysis.img.file.size())
            continue;
        const auto data = decoded::Bytes(analysis.img.file).subspan(section.raw, bytes);
        for (uint32_t offset = 0; offset <= bytes - table_size; offset += 4) {
            if (decoded::Word(data, offset + 0x0c) != plan->scalar ||
                decoded::Word(data, offset + 0x18) != pair)
                continue;
            const auto table = data.subspan(offset, table_size);
            for (uint32_t slot = 0; slot < table_size; slot += 4)
                if (!analysis.functions.contains(decoded::Word(table, slot))) return {};
            if (!methods.empty() && !std::ranges::equal(methods, table)) return {};
            const uint64_t vtable = uint64_t(section.va) + offset;
            if (vtable + table_size > UINT32_MAX) return {};
            methods = table;
            plan->vtables.push_back(uint32_t(vtable));
        }
    }
    if (plan->vtables.empty()) return {};
    std::sort(plan->vtables.begin(), plan->vtables.end());
    plan->pair = pair;
    return plan;
}

}  // namespace temp_recomp
