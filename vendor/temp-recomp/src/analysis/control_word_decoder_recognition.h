#pragma once

#include "movie_wait_recognition.h"
#include <array>

namespace temp_recomp {

struct ControlWordDecoder {
    static constexpr uint32_t bytes = 259;
    static constexpr uint32_t reader_bytes = 199;
    static constexpr uint32_t first_group = 22;
    static constexpr uint32_t literal_return = 103;
    static constexpr uint32_t match_return = 115;
    uint32_t reader, slot, buffers, cursor, allowance, window_units;
};

inline std::optional<ControlWordDecoder> RecognizeControlWordDecoder(
    const Analysis& analysis, uint32_t entry) {
    namespace decoded = movie_wait_detail;
    using Decoder = ControlWordDecoder;
    const decoded::Image image(analysis);
    const auto lead = image.Code(entry, 4);
    if (lead.size() != 4 || decoded::Word(lead, 0) != 0x8b10ec83u ||
        entry > UINT32_MAX - Decoder::bytes) return {};

    const auto decoder = image.Code(entry, Decoder::bytes);
    if (!decoded::Match(decoder, Decoder::bytes, {23, 31, 42, 55, 99, 111, 156, 161, 167, 173},
                        0x9e88e5d71ab0fe87ull) ||
        !image.Body(entry, Decoder::bytes) || !image.HasOnlyHeadEntry(entry, Decoder::bytes) ||
        !image.HasImageByte(decoded::Word(decoder, 156)) ||
        !image.WritableWord(decoded::Word(decoder, 167))) return {};

    const auto reader_entry = decoded::Relative(decoder, entry, 23);
    for (uint32_t call : {22u, 30u, 41u, 54u, 98u, 110u})
        if (!image.CallAt(entry + call, reader_entry)) return {};
    for (uint32_t call : {160u, 172u})
        if (!image.CallAt(entry + call, decoded::Relative(decoder, entry, call + 1))) return {};
    if (reader_entry > UINT32_MAX - Decoder::reader_bytes) return {};
    const auto reader = image.Code(reader_entry, Decoder::reader_bytes);
    if (!decoded::Match(reader, Decoder::reader_bytes,
                        {1, 8, 14, 19, 32, 37, 49, 55, 61, 68, 73, 81, 93, 101,
                         112, 117, 126, 132, 141, 154, 159, 168, 173, 180, 188},
                        0x442a5479743d77edull) ||
        !image.Body(reader_entry, Decoder::reader_bytes) ||
        !image.HasOnlyHeadEntry(reader_entry, Decoder::reader_bytes) ||
        !decoded::SameCell(image, reader, {1, 126, 141, 154, 168}) ||
        !decoded::SameCell(image, reader, {14, 61, 68, 81, 101}) ||
        !decoded::SameCell(image, reader, {19, 49, 55, 159})) return {};

    for (uint32_t call : {36u, 111u, 131u, 187u})
        if (!image.CallAt(reader_entry + call, decoded::Relative(reader, reader_entry, call + 1))) return {};
    for (size_t operand : {8u, 73u, 93u, 117u, 180u})
        if (!image.WritableWord(decoded::Word(reader, operand))) return {};
    for (size_t operand : {32u, 173u})
        if (!image.HasImageByte(decoded::Word(reader, operand))) return {};
    const uint32_t buffers = decoded::Word(reader, 8);
    if (buffers > UINT32_MAX - 4 || !image.WritableWord(buffers + 4)) return {};
    std::array<uint32_t, 6> cells{decoded::Word(reader, 1), buffers, buffers + 4,
                                  decoded::Word(reader, 14), decoded::Word(reader, 19),
                                  decoded::Word(reader, 73)};
    std::sort(cells.begin(), cells.end());
    if (std::adjacent_find(cells.begin(), cells.end()) != cells.end()) return {};
    return Decoder{reader_entry, decoded::Word(reader, 1), decoded::Word(reader, 8),
                   decoded::Word(reader, 14), decoded::Word(reader, 19), decoded::Word(reader, 73)};
}

} // namespace temp_recomp
