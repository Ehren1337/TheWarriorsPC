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
// Legacy Xbox surface copy carried forward from runtime/gpu/texture.cpp.
#pragma once

#include "xbox_texture_codec.h"

namespace temp_recomp::xbox_texture {

inline uint32_t DepositCopyCoordinate(uint32_t v, uint32_t mask) {
    uint32_t r = 0;
    for (uint32_t bit = 1; mask; bit <<= 1) {
        uint32_t low = mask & (~mask + 1);
        if (v & bit) r |= low;
        mask &= mask - 1;
    }
    return r;
}

template<class ReadWord, class Map>
bool CopyLegacySurface(const TextureDesc& a, const TextureDesc& b,
                       uint32_t count, uint32_t rects, uint32_t points,
                       ReadWord read_word, Map map) {
    const FormatInfo &fa = Format(a.format), &fb = Format(b.format);
    // DXT copies whole 4x4 blocks, rows of blocks in memory
    const bool block = fa.compressed;
    if (block != fb.compressed || (block && a.format != b.format) || fa.bits != fb.bits || fa.bits < 8) return false;
    uint32_t bpp = block ? fa.bits : fa.bits / 8, u = block ? 4 : 1;
    uint32_t ax, ay, az, bx, by, bz;
    SwizzleMasks(a.width, a.height, 1, ax, ay, az);
    SwizzleMasks(b.width, b.height, 1, bx, by, bz);
    auto addr = [&](const TextureDesc& d, uint32_t mx, uint32_t my, uint32_t x, uint32_t y) {
        if (block) return d.data + (y * ((d.width + 3) / 4) + x) * bpp;
        return d.data + (d.linear ? y * d.pitch + x * bpp : (DepositCopyCoordinate(x, mx) | DepositCopyCoordinate(y, my)) * bpp);
    };
    int32_t aw = int32_t((a.width + u - 1) / u), ah = int32_t((a.height + u - 1) / u);
    int32_t bw = int32_t((b.width + u - 1) / u), bh = int32_t((b.height + u - 1) / u);
    uint32_t n = count && rects ? count : 1;
    for (uint32_t i = 0; i < n; i++) {
        int32_t x0 = 0, y0 = 0, x1 = int32_t(a.width), y1 = int32_t(a.height), dx = 0, dy = 0;
        if (count && rects) {
            uint32_t r = rects + i * 16;
            x0 = int32_t(read_word(r));
            y0 = int32_t(read_word(r + 4));
            x1 = int32_t(read_word(r + 8));
            y1 = int32_t(read_word(r + 12));
            dx = x0;
            dy = y0;
        }
        if (points) {
            dx = int32_t(read_word(points + i * 8));
            dy = int32_t(read_word(points + i * 8 + 4));
        }
        int32_t U = int32_t(u);
        x0 /= U, y0 /= U, dx /= U, dy /= U, x1 = (x1 + U - 1) / U, y1 = (y1 + U - 1) / U;
        for (int32_t y = std::max(y0, 0); y < std::min(y1, ah); y++)
            for (int32_t x = std::max(x0, 0); x < std::min(x1, aw); x++) {
                int32_t tx = dx + x - x0, ty = dy + y - y0;
                if (tx < 0 || ty < 0 || tx >= bw || ty >= bh) continue;
                std::memcpy(map(addr(b, bx, by, uint32_t(tx), uint32_t(ty))),
                            map(addr(a, ax, ay, uint32_t(x), uint32_t(y))), bpp);
            }
    }
    return true;
}

} // namespace temp_recomp::xbox_texture
