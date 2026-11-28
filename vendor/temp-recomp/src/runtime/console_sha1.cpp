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
    for (int i = 0; i < 80; ++i) {
        uint32_t f, k;
        if (i < 20) f = (b & c) | (~b & d), k = 0x5A827999;
        else if (i < 40) f = b ^ c ^ d, k = 0x6ED9EBA1;
        else if (i < 60) f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
        else f = b ^ c ^ d, k = 0xCA62C1D6;
        const uint32_t next = std::rotl(a, 5) + f + e + k + words[i];
        e = d;
        d = c;
        c = std::rotl(b, 30);
        b = a;
        a = next;
    }
    s.h[0] += a;
    s.h[1] += b;
    s.h[2] += c;
    s.h[3] += d;
    s.h[4] += e;
}

void Update(Sha& state, const uint8_t* data, size_t len) {
    constexpr size_t block = sizeof(Sha::buf);
    const size_t used = state.bytes % block;
    state.bytes += len;
    if (used) {
        const size_t head = std::min(block - used, len);
        std::memcpy(state.buf + used, data, head);
        if (head < block - used) return;
        Block(state, state.buf);
        data += head;
        len -= head;
    }
    const size_t full = len - len % block;
    if (full) {
        for (size_t offset = 0; offset < full; offset += block) Block(state, data + offset);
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
