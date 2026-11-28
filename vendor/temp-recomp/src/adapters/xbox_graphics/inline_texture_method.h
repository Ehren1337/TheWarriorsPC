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
// Method predicate carried forward from runtime/xdk/inline_texture.h.
#pragma once

#include <cstdint>

namespace xdk {

constexpr bool IsInlineTextureMethod(uint32_t m) {
    if ((m & 3) || m < 0x1b00 || m >= 0x1c00) return false;
    const auto field = (m - 0x1b00) & 63;
    return field == 0 || field == 4 || field == 8 || field == 12 || field == 16 || field == 20 ||
           field == 28 || field == 32 || field == 36 ||
           (m >= 0x1b40 && field >= 40);
}

} // namespace xdk
