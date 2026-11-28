#pragma once

#include "movie_wait_recognition.h"

#include <array>

namespace temp_recomp {

inline constexpr uint32_t inflate_table_builder_bytes = 1256;

// The adapter implements this exact stack/register contract. The matched
// routine has no external call or absolute data address. Interior entries
// have their own translations, so only the complete head is replaceable.
inline bool RecognizeInflateTableBuilder(const Analysis& analysis, uint32_t entry) {
    namespace decoded = movie_wait_detail;
    if (entry > UINT32_MAX - inflate_table_builder_bytes ||
        !analysis.functions.contains(entry) || analysis.speculative_gap_entries.contains(entry))
        return false;
    const uint32_t end = entry + inflate_table_builder_bytes;
    const decoded::Image image(analysis);
    const auto head = image.Code(entry, 6);
    constexpr std::array<uint8_t, 6> stack_frame{0x81, 0xec, 0xfc, 0, 0, 0};
    if (!std::equal(head.begin(), head.end(), stack_frame.begin(), stack_frame.end()) ||
        !decoded::Match(image.Code(entry, inflate_table_builder_bytes), inflate_table_builder_bytes, {},
                        0x15b0dc5dbaef671dull))
        return false;
    const auto trace = analysis.cfg.trace.lower_bound(entry);
    const auto hook = analysis.cfg.hooks.lower_bound(entry);
    if ((trace != analysis.cfg.trace.end() && *trace < end) ||
        (hook != analysis.cfg.hooks.end() && hook->first < end))
        return false;

    const auto body = analysis.Body(entry);
    if (body.empty() || body.front() != entry || body.back() != end - 1)
        return false;
    const auto contains = [&](uint32_t address) {
        return std::binary_search(body.begin(), body.end(), address);
    };
    for (uint32_t at : body) {
        const auto* instruction = analysis.InsnAt(at);
        if (!instruction || !instruction->len || instruction->len > end - at)
            return false;
        switch (instruction->flow) {
            case Flow::Ret:
                if (instruction->len != 1 || image.Code(at, 1).front() != 0xc3) return false;
                break;
            case Flow::Jmp:
                if (!contains(instruction->target)) return false;
                break;
            case Flow::Jcc:
                if (!contains(instruction->target) || !contains(at + instruction->len)) return false;
                break;
            case Flow::Normal:
                if (!contains(at + instruction->len)) return false;
                break;
            default:
                return false;
        }
    }
    return true;
}

} // namespace temp_recomp
