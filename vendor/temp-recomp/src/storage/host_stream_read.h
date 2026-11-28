#pragma once

#include <cstddef>
#include <cstdio>

namespace temp_recomp::storage {

// The caller owns the stream lock, has positioned it for this request, and
// has prepared the destination for host writes.
inline std::size_t ReadHostStream(std::FILE* stream, void* destination,
                                  std::size_t length, bool protected_byte) {
#ifdef _WIN32
    if (protected_byte && length == 1) {
        const int value = _fgetc_nolock(stream);
        if (value == EOF) return 0;
        *static_cast<unsigned char*>(destination) = static_cast<unsigned char>(value);
        return 1;
    }
#else
    (void)protected_byte;
#endif
    return std::fread(destination, 1, length, stream);
}

// Inspect only a short transfer on a stream positioned for this request.
// A true EOF has its own indicator. Clear a failed read so the caller can
// seek to the first unread byte and retry.
inline bool ShortHostReadReachedEof(std::FILE* stream) {
    if (std::feof(stream)) return true;
    std::clearerr(stream);
    return false;
}

} // namespace temp_recomp::storage
