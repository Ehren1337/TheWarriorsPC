/*
MIT License

Copyright (c) 2026 TGP482

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
*/
#include "console_sha1.h"

#include <algorithm>
#include <bit>
#include <cstring>

#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
#include <cpuid.h>
#include <immintrin.h>
#endif

namespace crypto {
namespace {

struct Sha {
    uint32_t h[5];
    uint64_t bytes;
    uint8_t buf[64];
};
static_assert(sizeof(Sha) == 96 && offsetof(Sha, bytes) == 24 && offsetof(Sha, buf) == 32);

void Block(Sha& s, const uint8_t* p) {
    uint32_t words[80];
    for (int i = 0; i < 16; ++i) {
        words[i] = uint32_t(p[i * 4]) << 24 | uint32_t(p[i * 4 + 1]) << 16 |
                   uint32_t(p[i * 4 + 2]) << 8 | p[i * 4 + 3];
    }
    for (int i = 16; i < 80; ++i) {
        words[i] = std::rotl(words[i - 3] ^ words[i - 8] ^ words[i - 14] ^ words[i - 16], 1);
    }
    uint32_t a = s.h[0], b = s.h[1], c = s.h[2], d = s.h[3], e = s.h[4];
    const auto rounds = [&](int first, uint32_t constant, auto mix) {
        for (int i = first; i < first + 20; ++i) {
            const uint32_t next = std::rotl(a, 5) + mix(b, c, d) + e + constant + words[i];
            e = d;
            d = c;
            c = std::rotl(b, 30);
            b = a;
            a = next;
        }
    };
    const auto parity = [](uint32_t x, uint32_t y, uint32_t z) { return x ^ y ^ z; };
    rounds(0, 0x5A827999, [](uint32_t x, uint32_t y, uint32_t z) { return (x & y) | (~x & z); });
    rounds(20, 0x6ED9EBA1, parity);
    rounds(40, 0x8F1BBCDC, [](uint32_t x, uint32_t y, uint32_t z) { return (x & y) | (x & z) | (y & z); });
    rounds(60, 0xCA62C1D6, parity);
    s.h[0] += a;
    s.h[1] += b;
    s.h[2] += c;
    s.h[3] += d;
    s.h[4] += e;
}

#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
bool HasShaInstructions() noexcept {
    static const bool available = [] {
        unsigned eax, ebx, ecx, edx;
        return __get_cpuid(1, &eax, &ebx, &ecx, &edx) && (ecx & bit_SSSE3) &&
            __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) && (ebx & bit_SHA);
    }();
    return available;
}

template<unsigned phase>
[[gnu::target("sha,ssse3"), gnu::always_inline]]
inline void HardwareRounds(__m128i& state, __m128i& previous, __m128i (&words)[4]) {
    for (unsigned group = phase * 5; group < (phase + 1) * 5; ++group) {
        const unsigned i = group % 4;
        if (group >= 4) {
            // Generate four new schedule words from the rolling sixteen-word window.
            const auto adjacent = _mm_sha1msg1_epu32(words[i], words[(i + 1) % 4]);
            const auto middle = _mm_xor_si128(adjacent, words[(i + 2) % 4]);
            words[i] = _mm_sha1msg2_epu32(middle, words[(i + 3) % 4]);
        }
        // After the first group, E is derived from A four rounds earlier.
        const auto message = group == 0 ? _mm_add_epi32(previous, words[i])
                                        : _mm_sha1nexte_epu32(previous, words[i]);
        previous = state;
        state = _mm_sha1rnds4_epu32(state, message, phase);
    }
}

[[gnu::target("sha,ssse3"), gnu::noinline]]
void CompressWithInstructions(Sha& state, const uint8_t* data, size_t bytes) {
    // The instructions hold A and the first message word in the high lane.
    constexpr int reverse_words = _MM_SHUFFLE(0, 1, 2, 3);
    const auto reverse_bytes = _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    __m128i stored;
    std::memcpy(&stored, state.h, sizeof(stored));
    auto abcd = _mm_shuffle_epi32(stored, reverse_words);
    auto e = _mm_set_epi32(static_cast<int32_t>(state.h[4]), 0, 0, 0);
    for (size_t offset = 0; offset < bytes; offset += sizeof(Sha::buf)) {
        const auto saved_abcd = abcd;
        auto previous = e;
        __m128i words[4];
        for (unsigned i = 0; i < 4; ++i) {
            __m128i input;
            std::memcpy(&input, data + offset + i * sizeof(input), sizeof(input));
            words[i] = _mm_shuffle_epi8(input, reverse_bytes);
        }
        HardwareRounds<0>(abcd, previous, words);
        HardwareRounds<1>(abcd, previous, words);
        HardwareRounds<2>(abcd, previous, words);
        HardwareRounds<3>(abcd, previous, words);
        abcd = _mm_add_epi32(abcd, saved_abcd);
        e = _mm_sha1nexte_epu32(previous, e);
    }
    stored = _mm_shuffle_epi32(abcd, reverse_words);
    std::memcpy(state.h, &stored, sizeof(stored));
    state.h[4] = static_cast<uint32_t>(_mm_cvtsi128_si32(_mm_srli_si128(e, 12)));
}
#endif

void Compress(Sha& state, const uint8_t* data, size_t bytes) {
#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__))
    if (HasShaInstructions()) {
        CompressWithInstructions(state, data, bytes);
        return;
    }
#endif
    for (size_t offset = 0; offset < bytes; offset += sizeof(Sha::buf)) Block(state, data + offset);
}

void Update(Sha& state, const uint8_t* data, size_t len) {
    constexpr size_t block = sizeof(Sha::buf);
    const size_t used = state.bytes % block;
    state.bytes += len;
    if (used) {
        const size_t head = std::min(block - used, len);
        std::memcpy(state.buf + used, data, head);
        if (head < block - used) return;
        Compress(state, state.buf, block);
        data += head;
        len -= head;
    }
    const size_t full = len - len % block;
    if (full) {
        Compress(state, data, full);
        // The last complete block stays in the guest-visible context, including
        // bytes beyond a following partial block.
        std::memcpy(state.buf, data + full - block, block);
        data += full;
        len -= full;
    }
    if (len) std::memcpy(state.buf, data, len);
}

}  // namespace

void ShaInit(void* ctx) {
    Sha s;
    // Preserve the reserved bytes as well as the numerical state.
    std::memset(&s, 0, sizeof(s));
    s.h[0] = 0x67452301;
    s.h[1] = 0xEFCDAB89;
    s.h[2] = 0x98BADCFE;
    s.h[3] = 0x10325476;
    s.h[4] = 0xC3D2E1F0;
    std::memcpy(ctx, &s, sizeof(s));
}

void ShaUpdate(void* ctx, const uint8_t* data, size_t len) {
    if (!len) return;
    Sha state;
    std::memcpy(&state, ctx, sizeof(state));
    Update(state, data, len);
    std::memcpy(ctx, &state, sizeof(state));
}

void ShaFinal(void* ctx, uint8_t digest[20]) {
    Sha state;
    std::memcpy(&state, ctx, sizeof(state));
    const uint64_t bits = state.bytes * 8;
    const auto residue = state.bytes % sizeof(state.buf);
    constexpr uint8_t padding[64]{0x80};
    Update(state, padding, residue < 56 ? 56 - residue : 120 - residue);
    uint8_t length[8];
    for (int i = 0; i < 8; ++i) length[i] = uint8_t(bits >> (56 - i * 8));
    Update(state, length, sizeof(length));
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j) digest[i * 4 + j] = uint8_t(state.h[i] >> (24 - j * 8));
    std::memcpy(ctx, &state, sizeof(state));
}

void Hmac(const uint8_t* key, size_t key_len, const uint8_t* a, size_t a_len,
          const uint8_t* b, size_t b_len, uint8_t digest[20]) {
    uint8_t k[64]{};
    Sha s;
    if (key_len > sizeof(k)) {
        ShaInit(&s);
        ShaUpdate(&s, key, key_len);
        ShaFinal(&s, k);
    } else if (key_len) {
        std::memcpy(k, key, key_len);
    }
    uint8_t ipad[64], opad[64];
    for (int i = 0; i < 64; ++i) {
        ipad[i] = k[i] ^ 0x36;
        opad[i] = k[i] ^ 0x5C;
    }
    uint8_t inner[20];
    ShaInit(&s);
    ShaUpdate(&s, ipad, sizeof(ipad));
    if (a) ShaUpdate(&s, a, a_len);
    if (b) ShaUpdate(&s, b, b_len);
    ShaFinal(&s, inner);
    ShaInit(&s);
    ShaUpdate(&s, opad, sizeof(opad));
    ShaUpdate(&s, inner, sizeof(inner));
    ShaFinal(&s, digest);
}

}  // namespace crypto
