#pragma once

#include "movie_wait_recognition.h"
#include "../runtime/ieee_crc32.h"

namespace temp_recomp {

struct Crc32Routine {
    static constexpr uint32_t bytes = 298;
    uint32_t table;
};

// Match the complete cdecl leaf and verify all nine relocated table reads.
inline std::optional<Crc32Routine> RecognizeCrc32(const Analysis& analysis, uint32_t entry) {
    namespace decoded = movie_wait_detail;
    const std::initializer_list<size_t> relocations{61, 84, 110, 136, 162, 188, 214, 240, 277};
    const decoded::Image image(analysis);
    const auto bytes = image.Code(entry, Crc32Routine::bytes);
    if (!decoded::Match(bytes, Crc32Routine::bytes, relocations, 0x529c543635bae78full))
        return {};
    const uint32_t table = decoded::Word(bytes, *relocations.begin());
    for (const auto at : relocations)
        if (decoded::Word(bytes, at) != table) return {};

    const auto* section = analysis.img.SectionAt(table);
    const uint64_t table_end = uint64_t(table) + 1024;
    if (!section || (section->flags & xbe::kWritable) || table % alignof(uint32_t) ||
        table_end > uint64_t(section->va) + section->vsize ||
        table_end > uint64_t(section->va) + section->rsize) return {};
    for (uint32_t index = 0; index < 256; ++index) {
        uint32_t value;
        if (!analysis.img.Read32(table + index * 4, value) ||
            value != IeeeCrcTables[0][index]) return {};
    }
    if (!image.Body(entry, Crc32Routine::bytes) || !image.HasOnlyHeadEntry(entry, Crc32Routine::bytes))
        return {};
    return Crc32Routine{table};
}

}  // namespace temp_recomp
