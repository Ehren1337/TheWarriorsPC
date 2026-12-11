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
#pragma once

#include "xbox_fixed_pixel.h"
#include "xbox_pixel_combiner.h"

namespace gpu {

enum TexKind : uint8_t { kTexNone, kTex2D, kTex3D, kTexCube };

struct TexInfo {
    uint8_t kind = kTexNone;
    uint8_t rect = 0;    // kTexRect: linear texture, coordinates in texels; the signed channels above it
    uint8_t shadow = 0;  // depth texture: 1 D24, 2 D16
    uint8_t flags = 0;   // bits 0 and 1 are a backend extension's
};
enum : uint8_t {
    kTexArraySlice = 8, // Texture2DArray SRV of one 2D image
    kTexWide = 4,  // an upscaled target shrunk by the pass: each tap averaged over console texels
    kTexClampWithBorderU = 16,
    kTexClampWithBorderV = 32,
    kTexQuincunx = 64,   // the console's blur filters over LOD 0
    kTexGaussian = 128,
};

// TexInfo::rect
enum : uint8_t {
    kTexRect = 3,
    kTexSignedRaw = 8,    // the signed channels are stored as they are, not with the top bit flipped
    kTexSignedShift = 4,  // ImageSignedChannels from here
};

struct PixelKey {
    uint64_t native_fixed_key = 0;
    uint64_t native_combiner_key = 0;
    PixelTextureModes native_textures;
    uint32_t programmable = 0;
    // combiners, straight from D3DPIXELSHADERDEF
    uint32_t count = 0, rgb_in[8] = {}, rgb_out[8] = {}, a_in[8] = {}, a_out[8] = {}, final_abcd = 0, final_efg = 0;
    uint32_t tex_modes = 0, dot_mapping = 0, input_texture = 0, compare_mode = 0;
    // fixed function stages: colorop, arg1, arg2, arg0, alphaop, arg1, arg2, arg0, result
    uint32_t ff[4][9] = {};
    TexInfo tex[4];
    uint32_t alphakill = 0;  // bit per stage
    uint32_t flat = 0, two_sided = 0;
    uint32_t proj = 0;       // fixed function: bit per stage sampled at coordinates divided by w
    uint32_t quad = 0;       // a screen quad: QuadHlsl
    uint32_t signed_source = 0;  // a signed blend equation's draw: the output bytes as two's complement
    uint32_t reserved = 0;
    bool operator==(const PixelKey& o) const;
};

// Renderer lookup identity only. Compiled-source/disk-cache hashes are unchanged.
uint64_t PixelShaderKey(const PixelKey&);

std::string PixelHlsl(const PixelKey& k, const PixelCombinerProgram* native = nullptr, const FixedPixelProgram* fixed = nullptr);
std::string PixelHlsl(const PixelKey& k, const PixelCombinerProgram* native, const FixedPixelProgram* fixed,
                      temp_recomp::XboxPixelArithmetic arithmetic);
// a screen quad's vertex or pixel shader: texture coordinates as the quad was drawn, before its far edges were pulled out
std::string QuadHlsl(std::string s);

} // namespace gpu
