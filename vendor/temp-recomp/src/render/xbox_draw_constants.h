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

#include <cstddef>
#include <cstdint>

namespace gpu {

// the constant buffer layout both stages share, register b1
struct DrawConstants {
    float surf[4];      // target width, height, 1 / depth scale, first host pixel center in console pixels (f24 rhw: frame offset)
    float fog[4];       // start, end, density, mode
    float fog_color[4];
    float misc[4];      // alpha ref, alpha func, shadow func, specular
    float pc[18][4];    // combiner c0 c1 per stage, then final c0 c1
    float tfactor[4];
    float texsize[4][4];
    float bump[4][4];   // 00 01 10 11
    float bumpl[4][4];  // scale offset
    float wvp[16];      // fixed function
    float ext[4];       // a backend extension's, declared by ShaderHooks::Constants
    float spread[4][4]; // kTexWide: tap step in uv, taps per axis
    // fixed function, lit in view space
    float wv[16];
    float wvn[16];       // normals: inverse transpose of wv
    float tm[4][16];     // texture transforms
    float mat[5][4];     // material diffuse, ambient, specular, emissive, power
    float amb[4];        // D3DRS_AMBIENT
    float lt[8][7][4];   // per light: diffuse, specular, ambient, position range, direction falloff, attenuation, cos theta/2 phi/2
    float native_eye[4]; // optional native reflection suffix; old shader layout stays unchanged
    float native_f24[4]; // raw offset, logical/native derivative scales, slope factor
    // Optional fixed function vertex blending suffix, declared only by shaders that blend: world 1-3 times view, their
    // normal matrices, and projection with the viewport (wv and wvn above are world 0's).
    float wvb[3][16];
    float wvnb[3][16];
    float pv[16];
};

inline constexpr uint32_t kDrawConstantsBaseBytes=offsetof(DrawConstants,native_eye);
// The cbuffer sizes a shader can declare: the base, with native_eye, with native_f24 too, and with the blend suffix.
inline constexpr uint32_t kDrawConstantsLayouts[]={kDrawConstantsBaseBytes,uint32_t(offsetof(DrawConstants,native_f24)),
    uint32_t(offsetof(DrawConstants,wvb)),uint32_t(sizeof(DrawConstants))};
static_assert(kDrawConstantsBaseBytes==2080&&offsetof(DrawConstants,native_f24)==2096&&offsetof(DrawConstants,wvb)==2112);
// Only shaders that blend reach the last 256 byte block; the others' reflected prefix keeps their upload where it was.
static_assert(sizeof(DrawConstants)==2560&&((offsetof(DrawConstants,wvb)+255)&~255u)==((kDrawConstantsBaseBytes+255)&~255u));

} // namespace gpu
