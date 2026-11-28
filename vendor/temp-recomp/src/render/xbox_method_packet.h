#pragma once

#include <cstdint>

namespace xdk {

// Framing for ordinary method packets. Control words and native transport
// records are handled by their own readers before this path is considered.
struct MethodPacket {
    uint32_t header;

    constexpr uint32_t Method() const noexcept { return header & 0x1ffcu; }
    constexpr uint32_t WordCount() const noexcept { return (header >> 18) & 0x7ffu; }
    constexpr uint32_t PayloadBytes() const noexcept { return WordCount() * 4u; }
    constexpr bool Fits(uint32_t available_payload) const noexcept {
        return !(header & 0xa0030003u) && PayloadBytes() <= available_payload;
    }
    constexpr uint32_t MethodAt(uint32_t word) const noexcept {
        return (header & 0x40000000u) ? Method() : Method() + word * 4u;
    }
};

} // namespace xdk
