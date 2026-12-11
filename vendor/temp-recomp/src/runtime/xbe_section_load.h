// Adapted from the project's XboxXBERecomp section loader. See vendor/licenses/XboxXBERecomp/LICENSE.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>

namespace temp_recomp {

enum class XbeSectionLoad { Loaded, InvalidRange, CommitFailed, ReadFailed };

// The caller commits the section and publishes its first reference after the
// payload and zero-filled tail have been initialized.
template<class Image, class Commit>
XbeSectionLoad LoadXbeSection(const Image& image, uint32_t address, uint32_t size,
                              uint32_t raw_offset, uint32_t raw_size, Commit&& commit) {
    if (uint64_t(address) + size > uint64_t(UINT32_MAX) + 1 ||
        (raw_size && uint64_t(raw_offset) + raw_size > image.RawSize()))
        return XbeSectionLoad::InvalidRange;
    if (!size) return XbeSectionLoad::Loaded;

    std::span<uint8_t> destination = commit(address, size);
    if (destination.size() != size) return XbeSectionLoad::CommitFailed;

    const auto copied = std::min(size, raw_size);
    if (copied && !image.ReadRaw(raw_offset, destination.first(copied)))
        return XbeSectionLoad::ReadFailed;
    const auto tail = destination.subspan(copied);
    if (!tail.empty()) std::memset(tail.data(), 0, tail.size());
    return XbeSectionLoad::Loaded;
}

} // namespace temp_recomp
