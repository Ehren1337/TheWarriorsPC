#pragma once

#include <bit>
#include <cstdint>

namespace temp_recomp {

constexpr bool IsFloat16Depth(uint32_t format) {
    return format == 0x2d || format == 0x31;
}

constexpr bool IsF24Depth(uint32_t format) {
    return format == 0x2b || format == 0x2f;
}

// Match the 5849 API clear packet. The source multiplies in x87, stores
// a double and takes its exponent and upper mantissa bits. Zero is special.
inline uint16_t SourceF16ClearCode(double normalized) {
    if (normalized == 0) return 0;
    const auto high = uint32_t(std::bit_cast<uint64_t>(normalized * 511.9375) >> 32);
    return static_cast<uint16_t>((high >> 8) - 0x8000);
}

inline uint32_t SourceF24ClearCode(double normalized) {
    if (normalized == 0) return 0;
    const auto high = uint32_t(std::bit_cast<uint64_t>(normalized * 1.0e30) >> 32);
    return ((high - 0x08000000u) >> 4) & 0xffffffu;
}

constexpr float DecodeF16DepthCode(uint16_t code) {
    return code ? std::bit_cast<float>(0x3c000000u + (uint32_t(code) << 11)) / 511.9375f : 0.0f;
}

// The 24-bit code fits exactly in float32. Scaling by a power of two
// retains all bits in [0, 1), including the least nonzero raw depth.
constexpr float StoreF24DepthCode(uint32_t code) {
    return float(code & 0xffffffu) * 0x1p-24f;
}

inline uint32_t LoadF24DepthCode(float native) {
    return native >= 1.0f ? 0xffffffu : uint32_t(native * 0x1p24f);
}

} // namespace temp_recomp
