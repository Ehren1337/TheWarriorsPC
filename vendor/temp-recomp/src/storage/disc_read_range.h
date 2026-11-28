#pragma once

#include <cstdint>

namespace temp_recomp::storage {

// A short read on a regular disc file reaches EOF only when all bytes
// promised by the file's directory extent have been transferred.
constexpr bool ShortDiscReadReachedEnd(std::uint32_t file_size, std::uint64_t start,
                                       std::uint32_t transferred) noexcept {
    return start >= file_size || transferred == file_size - start;
}

} // namespace temp_recomp::storage
