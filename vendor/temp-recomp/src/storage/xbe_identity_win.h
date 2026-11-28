#pragma once

#include <windows.h>
#include <bcrypt.h>

#include <array>
#include <cstdint>
#include <limits>
#include <span>

namespace temp_recomp {

inline bool TryNativeXbeSha1(std::span<const uint8_t> image, std::array<uint8_t, 20>& digest) noexcept {
    if (image.size() > (std::numeric_limits<ULONG>::max)())
        return false;

    // CNG's input parameter is writable in the ABI, although BCryptHash only reads it.
    UCHAR empty = 0;
    auto* input = image.empty() ? &empty : const_cast<PUCHAR>(image.data());
    return BCryptHash(BCRYPT_SHA1_ALG_HANDLE, nullptr, 0, input, static_cast<ULONG>(image.size()),
                      digest.data(), static_cast<ULONG>(digest.size())) >= 0;
}

}  // namespace temp_recomp
