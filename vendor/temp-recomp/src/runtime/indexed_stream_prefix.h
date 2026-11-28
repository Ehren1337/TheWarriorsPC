#pragma once

#include <cstdint>

namespace temp_recomp {

// Prove only a bounded sequence of single-word state writes. The original
// parser still owns validation, publication, and the command cursor.
// The caller protects the source bytes and excludes pending command rewrites.
template<class ReadHeader, class ScalarState>
bool IsIndexedStreamStatePrefix(uint32_t begin, uint32_t end,
                                ReadHeader read_header, ScalarState scalar_state) {
    constexpr uint32_t method_mask = 0x1ffcu;
    constexpr uint32_t single_word = 0x40000u;
    constexpr uint32_t packet_bytes = 8;
    constexpr uint32_t max_prefix_bytes = 16384;
    if (!begin || end < begin || (begin & 3) || ((end - begin) % packet_bytes) ||
        end - begin > max_prefix_bytes) return false;
    for (auto at = begin; at != end; at += packet_bytes) {
        const auto head = read_header(at);
        if ((head & ~method_mask) != single_word || !scalar_state(head & method_mask))
            return false;
    }
    return true;
}

} // namespace temp_recomp
