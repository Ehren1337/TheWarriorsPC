#pragma once

#include "movie_wait_recognition.h"

#include <array>

namespace temp_recomp {

struct StreamIntegerRead {
    uint32_t entry;
    uint32_t width;
    std::array<uint32_t, 4> read_calls;
    std::array<uint32_t, 4> error_calls;
};

// The routines assemble a little-endian integer from one-byte reads. Each
// short read has a separate indirect error callback. The callback table is
// supplied by the caller and can select a different implementation at runtime.
inline std::optional<StreamIntegerRead> RecognizeStreamIntegerRead(
    const Analysis& analysis, uint32_t entry) {
    struct Shape {
        uint32_t bytes;
        uint32_t width;
        uint64_t fingerprint;
        std::array<uint32_t, 4> reads;
        std::array<uint32_t, 4> errors;
    };
    static constexpr Shape shapes[] = {
        {143, 2, 0x3cc516d47d4d3549ull, {17, 74}, {42, 114}},
        {259, 4, 0xfa88a96f2193a515ull, {17, 74, 132, 190}, {42, 99, 157, 230}},
    };
    const movie_wait_detail::Image image(analysis);
    for (const auto& shape : shapes) {
        const auto code = image.Code(entry, shape.bytes);
        if (!movie_wait_detail::Match(code, shape.bytes, {}, shape.fingerprint) ||
            !image.Body(entry, shape.bytes) || !image.HasOnlyHeadEntry(entry, shape.bytes))
            continue;

        StreamIntegerRead found{entry, shape.width, {}, {}};
        for (size_t i = 0; i < shape.width; ++i) {
            found.read_calls[i] = entry + shape.reads[i];
            found.error_calls[i] = entry + shape.errors[i];
            const auto* read = analysis.InsnAt(found.read_calls[i]);
            const auto* error = analysis.InsnAt(found.error_calls[i]);
            if (!read || read->flow != Flow::CallIndirect || read->len != 3 ||
                !error || error->flow != Flow::CallIndirect || error->len != 3)
                return std::nullopt;
        }
        return found;
    }
    return std::nullopt;
}

} // namespace temp_recomp
