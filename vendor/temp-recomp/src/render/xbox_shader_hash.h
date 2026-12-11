#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

namespace gpu {

namespace shader_hash_detail {

template<size_t Bytes = std::dynamic_extent>
inline uint64_t HashBytes(const void* p, size_t n, uint64_t h) {
    // Process 16 bytes per 64 x 64 -> 128 bit multiply.
    if constexpr (Bytes != std::dynamic_extent) n = Bytes;
    constexpr uint64_t k0 = 0x9E3779B97F4A7C15ull, k1 = 0xE7037ED1A0B428DBull;
    auto mix = [](uint64_t a, uint64_t b) {
#if defined(__SIZEOF_INT128__)
        unsigned __int128 r = static_cast<unsigned __int128>(a) * b;
        return uint64_t(r) ^ uint64_t(r >> 64);
#else
        // Form the same 128-bit product from four 32-bit products.
        const uint64_t low = uint64_t(uint32_t(a)) * uint32_t(b);
        const uint64_t left = (a >> 32) * uint32_t(b);
        const uint64_t right = uint64_t(uint32_t(a)) * (b >> 32);
        const uint64_t middle = (low >> 32) + uint32_t(left) + uint32_t(right);
        const uint64_t high = (a >> 32) * (b >> 32) + (left >> 32) + (right >> 32) + (middle >> 32);
        return ((middle << 32) | uint32_t(low)) ^ high;
#endif
    };
    const uint8_t* b = static_cast<const uint8_t*>(p);
    uint64_t seed = h ^ k0;
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        uint64_t x, y;
        std::memcpy(&x, b + i, 8);
        std::memcpy(&y, b + i + 8, 8);
        seed = mix(x ^ k1, y ^ seed);
    }
    if (size_t r = n - i) {
        uint64_t x = 0, y = 0;
        if (r >= 8) {
            std::memcpy(&x, b + i, 8);
            std::memcpy(&y, b + n - 8, 8);
        } else {
            std::memcpy(&x, b + i, r);
        }
        seed = mix(x ^ k1, y ^ seed ^ r);
    }
    return mix(seed ^ k0, uint64_t(n) ^ k1);
}

} // namespace shader_hash_detail

// The fixed and variable forms retain exactly the same hash and seed.
template<size_t Bytes>
inline uint64_t HashFixed(const void* data, uint64_t seed) {
    return shader_hash_detail::HashBytes<Bytes>(data, Bytes, seed);
}

// Stable cache and program identity used by the existing renderer.
uint64_t Hash(const void* data, size_t size, uint64_t seed = 1469598103934665603ull);
uint64_t HashImageContent(const void* data, size_t size);

} // namespace gpu
