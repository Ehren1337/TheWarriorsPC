#pragma once

#include "movie_wait_recognition.h"

namespace temp_recomp {

struct CrtBufferedWriter {
    uint32_t entry, call, byte_writer;
};

// Only specialize the loop's direct call. The byte routine retains its
// original body, including count-only and failed-stream behavior.
inline std::vector<CrtBufferedWriter> FindCrtBufferedWriters(const Analysis& analysis) {
    namespace decoded = movie_wait_detail;
    constexpr uint32_t span_size = 55, span_call_operand = 35;
    constexpr uint32_t byte_size = 51, byte_call_operand = 34;
    const decoded::Image image(analysis);
    std::vector<CrtBufferedWriter> writers;
    for (const auto entry : analysis.functions) {
        const auto span = image.Code(entry, span_size);
        if (span.empty() || span.front() != 0xf6 ||
            !decoded::Match(span, span_size, {span_call_operand}, 0x6c3b520a7381ace2ull))
            continue;
        const auto byte = decoded::Relative(span, entry, span_call_operand);
        if (byte >= entry || !image.CallAt(entry + span_call_operand - 1, byte))
            continue;
        const auto single = image.Code(byte, byte_size);
        if (!decoded::Match(single, byte_size, {byte_call_operand}, 0x925a3ff5ad443ce7ull))
            continue;
        const auto fallback = decoded::Relative(single, byte, byte_call_operand);
        if (!image.CallAt(byte + byte_call_operand - 1, fallback) ||
            !image.Body(entry, span_size) || !image.Body(byte, byte_size) ||
            !image.HasOnlyHeadEntry(entry, span_size) || !image.HasOnlyHeadEntry(byte, byte_size))
            continue;
        writers.push_back({entry, entry + span_call_operand - 1, byte});
    }
    return writers;
}

} // namespace temp_recomp

