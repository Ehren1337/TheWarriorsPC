#pragma once

#include "movie_wait_recognition.h"

#include <array>

namespace temp_recomp {

struct BufferedFieldReader {
    static constexpr uint32_t wrapper_bytes = 38;
    static constexpr uint32_t reader_bytes = 275;
    uint32_t entry;
    uint32_t reader;
    uint32_t inner_return;
};

inline std::optional<BufferedFieldReader> RecognizeBufferedFieldReader(
    const Analysis& analysis, uint32_t entry) {
    namespace decoded = movie_wait_detail;
    constexpr uint32_t call = 14, refill = 27;
    const decoded::Image image(analysis);
    const auto wrapper = image.Code(entry, BufferedFieldReader::wrapper_bytes);
    if (!decoded::Match(wrapper, BufferedFieldReader::wrapper_bytes, {call + 1}, 0x7a5c2cbaf3d8c4fdull))
        return {};
    const auto reader = decoded::Relative(wrapper, entry, call + 1);
    const auto body = image.Code(reader, BufferedFieldReader::reader_bytes);
    if (!decoded::Match(body, BufferedFieldReader::reader_bytes, {refill + 1}, 0x00aba586ca8822faull) ||
        !image.CallAt(entry + call, reader) ||
        !image.CallAt(reader + refill, decoded::Relative(body, reader, refill + 1)) ||
        !image.Body(entry, BufferedFieldReader::wrapper_bytes) ||
        !image.Body(reader, BufferedFieldReader::reader_bytes) ||
        !image.HasOnlyHeadEntry(entry, BufferedFieldReader::wrapper_bytes) ||
        !image.HasOnlyHeadEntry(reader, BufferedFieldReader::reader_bytes))
        return {};
    return BufferedFieldReader{entry, reader, entry + call + 5};
}

struct BufferedFieldGroup {
    static constexpr uint32_t bytes = 175;
    static constexpr uint32_t narrow_return = 167;
    static constexpr uint32_t next_flags_bytes = 9;
};

inline bool RecognizeBufferedFieldGroup(const Analysis& analysis, uint32_t start) {
    namespace decoded = movie_wait_detail;
    using Group = BufferedFieldGroup;
    // The exact suffix replaces the caller flags before any use of the old
    // comparison flags. Entering at the suffix remains valid from other edges.
    constexpr std::array<uint8_t, Group::next_flags_bytes> next_flags{
        0x8b, 0x94, 0x24, 0xe0, 0, 0, 0, 0x85, 0xd2,
    };
    const decoded::Image image(analysis);
    const auto lead = image.Code(start, 4);
    if (lead.size() != 4 || decoded::Word(lead, 0) != 0xd024bc8bu ||
        start > UINT32_MAX - Group::bytes - Group::next_flags_bytes ||
        !decoded::Match(image.Code(start, Group::bytes), Group::bytes, {}, 0x23dfd987ea0f0eb4ull))
        return false;
    const auto suffix = image.Code(start + Group::bytes, Group::next_flags_bytes);
    return suffix.size() == next_flags.size() && std::equal(next_flags.begin(), next_flags.end(), suffix.begin()) &&
           image.Instructions(start, Group::bytes + Group::next_flags_bytes, false) &&
           image.HasOnlyHeadEntry(start, Group::bytes);
}

}  // namespace temp_recomp
