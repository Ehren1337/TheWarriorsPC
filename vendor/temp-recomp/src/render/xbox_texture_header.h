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
// D3DPixelContainer header reading from the project's Xbox texture runtime.
#pragma once

#include "xbox_texture_codec.h"

namespace temp_recomp::xbox_texture {

template<class ReadWord, class ResolvePhysical>
bool ReadTextureHeader(uint32_t header, TextureDesc& description,
                       ReadWord read_word, ResolvePhysical resolve_physical) {
    if (!header) return false;
    const uint32_t type = read_word(header) & 0x70000u;
    if (type != 0x40000u && type != 0x50000u) return false;

    const uint32_t format = read_word(header + 12);
    const uint32_t size = read_word(header + 16);
    description.data = resolve_physical(read_word(header + 4));
    DescribeLayout(format, size, description);
    return true;
}

} // namespace temp_recomp::xbox_texture
