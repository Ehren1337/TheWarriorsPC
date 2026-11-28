// The persisted display format is shared with XboxXBERecomp's boot adapter.
#pragma once

#include <array>
#include <cstdint>
#include <istream>
#include <optional>
#include <string>

namespace temp_recomp {

inline constexpr uint32_t PersistedDisplayMagic = 0x50535044;  // DPSP

struct PersistedDisplay {
    uint32_t block;
    uint32_t common;
    uint32_t format;
    uint32_t size;
    uint32_t pixel_bytes;
    bool marked;
    std::string picture;
};

// The adapter supplies guest storage, including any required layout prefix.
// Pixel reads finish before the caller publishes the guest header or address.
template<class Allocate, class ReadPixels, class Release>
std::optional<PersistedDisplay> LoadPersistedDisplayRecord(
        std::istream& input, Allocate&& allocate, ReadPixels&& read_pixels, Release&& release) {
    std::array<uint32_t, 7> header{};
    if (!input.read(reinterpret_cast<char*>(header.data()), sizeof(header)) ||
        header[0] != PersistedDisplayMagic || !header[4] || header[4] > 0x800000 || header[6] > 1040)
        return {};

    const auto block = allocate(header[4]);
    if (!block) return {};
    try {
        if (read_pixels(input, block, header[4])) {
            PersistedDisplay display{block, header[1], header[2], header[3], header[4], header[5] != 0, {}};
            display.picture.resize(header[6]);
            // The path is optional. Preserve the restored surface even if an
            // older or interrupted writer omitted the path suffix.
            if (!display.picture.empty() && !input.read(display.picture.data(), header[6]))
                display.picture.clear();
            return display;
        }
    } catch (...) {
        release(block);
        throw;
    }
    release(block);
    return {};
}

} // namespace temp_recomp
