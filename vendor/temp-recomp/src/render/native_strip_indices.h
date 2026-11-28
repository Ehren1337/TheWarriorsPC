#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace temp_recomp {

// Copy only live index bytes. Existing geometry ownership stores its index
// buffer in 32-bit words and records the actual 16-bit view separately.
inline const uint8_t* CopyNativeStripIndices(const uint8_t* source, uint32_t count,
                                             std::vector<uint32_t>& storage) {
    const size_t bytes = size_t(count) * sizeof(uint16_t);
    storage.resize((size_t(count) + 1) / 2);
    std::memcpy(storage.data(), source, bytes);
    return reinterpret_cast<const uint8_t*>(storage.data());
}

} // namespace temp_recomp
