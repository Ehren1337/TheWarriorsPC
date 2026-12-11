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
// Types from the bundled Xbox texture interface keep their original terms.
#pragma once

#include <cstdint>

namespace gpu {

// What the renderer uploads a console texture format as
enum class Host : uint8_t { BGRA8, BC1, BC2, BC3, R32F, R16Unorm, None };

struct FormatInfo {
    const char* name;
    uint8_t bits;      // bits per texel, or bytes per block for DXT formats
    bool swizzled;     // Morton order in memory
    bool compressed;   // 4x4 blocks
    bool depth;
    Host host;
};

// a D3DPixelContainer decoded
struct TextureDesc {
    uint32_t data = 0;  // guest virtual address of level 0
    uint32_t format = 0;
    uint32_t width = 1, height = 1, depth = 1, levels = 1;
    uint32_t pitch = 0;  // linear formats only
    bool cube = false;
    bool linear = false;
};

// Colour formats without stored alpha (X1R5G5B5, R5G6B5, X8R8G8B8, swizzled
// and linear). Decoding writes alpha 255 for them; a render target sampled
// through such a format must read alpha as one as well.
inline bool OpaqueColorFormat(uint32_t format) {
    switch (format) {
        case 0x03: case 0x05: case 0x07: case 0x11: case 0x1C: case 0x1E: return true;
        default: return false;
    }
}

// How the host stores a texture. One narrower or lower than its compressed 4x4 blocks is unpacked: a host image of
// blocks has whole ones, and the texels past the texture's edge would show.
inline Host HostStorage(const TextureDesc& d, const FormatInfo& f) {
    return f.compressed && !d.linear && (d.width < 4 || d.height < 4) ? Host::BGRA8 : f.host;
}

} // namespace gpu
