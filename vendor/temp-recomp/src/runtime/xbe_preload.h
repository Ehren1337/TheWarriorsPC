// Adapted from the boot loader in XboxXBERecomp (vendor/licenses/XboxXBERecomp/LICENSE).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

namespace temp_recomp {

// Reserve returns the writable bytes at the image's guest base. Check the
// entire layout before asking the host for any storage.
template<class Image, class Reserve>
bool LoadXbePreloads(const Image& image, uint32_t preload_flag, Reserve&& reserve, std::string& error) {
    constexpr size_t table_word = 0x120;
    constexpr size_t section_header_size = 56;
    constexpr size_t reference_offset = 0x18;
    constexpr std::array<uint8_t, 4> loaded_reference{1, 0, 0, 0};
    const auto fail = [&](const char* reason) {
        error = reason;
        return false;
    };
    const auto raw_size = image.RawSize();
    const auto image_size = image.image_size;
    if (uint64_t(image.base) + image_size > uint64_t(UINT32_MAX) + 1 ||
        image.header_size < table_word + sizeof(uint32_t) ||
        image.header_size > image_size || image.header_size > raw_size)
        return fail("XBE header does not fit the guest image");

    const auto table = image.U32(table_word);
    size_t table_offset = 0;
    if (!image.sections.empty()) {
        if (table < image.base || table - image.base > image_size ||
            image.sections.size() > (image_size - (table - image.base)) / section_header_size)
            return fail("XBE section table does not fit the guest image");
        table_offset = table - image.base;
    }
    for (const auto& section : image.sections) {
        if (!(section.flags & preload_flag)) continue;
        const auto bytes = std::min(section.rsize, section.vsize);
        if (!bytes) continue;
        if (section.va < image.base || section.va - image.base > image_size ||
            bytes > image_size - (section.va - image.base) ||
            section.raw > raw_size || bytes > raw_size - section.raw)
            return fail("XBE preload section does not fit its source or destination");
    }

    std::span<uint8_t> memory = reserve(image.base, image_size);
    if (memory.size() != image_size) return fail("Cannot reserve guest memory for XBE image");
    if (!image.ReadRaw(0, memory.first(image.header_size))) return fail("Cannot read XBE header");
    for (size_t index = 0; index < image.sections.size(); ++index) {
        const auto& section = image.sections[index];
        if (!(section.flags & preload_flag)) continue;
        const auto bytes = std::min(section.rsize, section.vsize);
        if (bytes && !image.ReadRaw(section.raw, memory.subspan(section.va - image.base, bytes)))
            return fail("Cannot read XBE preload section");
        const auto reference = table_offset + index * section_header_size + reference_offset;
        std::memcpy(memory.data() + reference, loaded_reference.data(), loaded_reference.size());
    }
    return true;
}

} // namespace temp_recomp
