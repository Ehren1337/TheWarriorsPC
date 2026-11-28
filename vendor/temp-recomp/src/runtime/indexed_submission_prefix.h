#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace temp_recomp {

// The input is an immutable snapshot taken under the current mapping and
// writer exclusions. Consume whole packets only. An unrecognized packet stays
// at the normal walk cursor, before any of its effects run.
template<class ApplyScalar, class InspectDraw, class ApplyDraw>
uint32_t ConsumeIndexedSubmissionPrefix(uint32_t begin, std::span<const uint32_t> words,
                                       ApplyScalar apply_scalar, InspectDraw inspect_draw,
                                       ApplyDraw apply_draw) {
    constexpr uint32_t single_word = 0x40000, method_mask = 0x1ffc;
    constexpr uint32_t begin_end = 0x417fc, source_fence = 0x41d70;
    if ((begin & 3) || words.size() > (UINT32_MAX - begin) / 4) return begin;
    const auto end = begin + uint32_t(words.size_bytes());
    const auto read = [&](uint32_t at) { return words[(at - begin) / 4]; };
    uint32_t at = begin;
    while (end - at >= 8) {
        const auto head = read(at);
        if (head == source_fence) break;
        if ((head & ~method_mask) == single_word && head != begin_end &&
            apply_scalar(head, read(at + 4))) {
            at += 8;
            continue;
        }
        if (head != begin_end) break;
        const auto run = inspect_draw(at, end, read);
        if (!run || run->end <= at || run->end > end || (run->end & 3)) break;
        apply_draw(at, *run, words);
        at = run->end;
    }
    return at;
}

} // namespace temp_recomp
