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
// Carried forward from the project's bundled runtime/gpu/texture.cpp.
#include "xbox_texture_bridge.h"
#include "xbox_legacy_surface_copy.h"
#include "xbox_texture_header.h"

#if !defined(TEMP_RECOMP_LINK_XBOX_TEXTURE_MEMORY)
#include "xbox_texture_memory.cpp"
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

#include "../runtime/guest_kernel_memory.h"
#include "../runtime/guest_memory.h"

namespace gpu {

bool Describe(uint32_t header, TextureDesc& d) {
    return temp_recomp::xbox_texture::ReadTextureHeader(header, d, kernel::R32, mem::VirtualFromPhysical);
}

void MarkDirty(uint32_t res) {
    if (!res) return;
    MarkDirtyData(mem::VirtualFromPhysical(kernel::R32(res + 4)));
}

bool DescribeSurface(const Surface& s, TextureDesc& d) {
    if (!s.header) return false;
    return Describe(s.header, d);
}

uint32_t SurfaceIdentity(const Surface&s){return SurfaceDescribed(s.native)?s.native.identity:mem::VirtualFromPhysical(s.data);}

void SurfaceSize(const Surface& s, uint32_t& w, uint32_t& h) {
    if(SurfaceDescribed(s.native)){
        if(!ValidSurfaceDescription(s.native))throw std::invalid_argument("Invalid native surface dimensions");
        w=s.native.width;h=s.native.height;return;
    }
    TextureDesc d;
    if (Describe(s.header, d)) {
        w = d.width;
        h = d.height;
    } else {
        w = 640;
        h = 480;
    }
}

bool CopySurfaceMemory(const Surface& src, const Surface& dst, uint32_t count, uint32_t rects, uint32_t points) {
    TextureDesc a, b;
    if (!DescribeSurface(src, a) || !DescribeSurface(dst, b)) return false;
    if (!temp_recomp::xbox_texture::CopyLegacySurface(a, b, count, rects, points,
            kernel::R32, kernel::HostPtr)) return false;
    MarkDirty(dst.header);
    return true;
}

// declarations

static uint32_t TypeSize(uint32_t t) {
    uint32_t kind = t & 15, count = (t >> 4) & 15;
    switch (kind) {
        case 0: return 4;                // D3DCOLOR
        case 1: case 5: return 2 * count;  // shorts
        case 2: return 4 * count;        // floats
        case 4: return count;            // bytes
        case 6: return 4;                // packed 11:11:10
        default: return 4 * count;
    }
}

void ParseDeclaration(VertexShader& vs) {
    int stream = 0;
    uint32_t offset = 0;
    vs.stream_stride.fill(0);
    for (size_t i = 0; i < vs.decl.size(); i++) {
        uint32_t t = vs.decl[i];
        if (t == 0xFFFFFFFF) break;  // D3DVSD_END
        uint32_t kind = t >> 29;
        if (kind == 1) {  // STREAM
            if (t & (1u << 28)) continue;  // tessellator stream
            vs.stream_stride[size_t(stream)] = std::max(vs.stream_stride[size_t(stream)], offset);
            stream = int(t & 15);
            offset = vs.stream_stride[size_t(stream)];
        } else if (kind == 2) {  // STREAMDATA
            if (t & (1u << 28)) {
                // SKIP counts dwords, SKIPBYTES bytes
                uint32_t n = (t >> 16) & 0xFF;
                offset += (t & (1u << 27)) ? n : n * 4;
            } else {
                uint32_t reg = t & 15, type = (t >> 16) & 0xFF;
                if (type != 0x02) vs.inputs[reg] = {stream, offset, type};  // 0x02 D3DVSDT_NONE
                offset += type == 0x02 ? 0 : TypeSize(type);
            }
        } else if (kind == 4) {  // CONSTMEM
            uint32_t count = (t >> 25) & 15, reg = t & 0xFF;
            for (uint32_t c = 0; c < count && i + 4 < vs.decl.size(); c++) {
                std::array<float, 4> v;
                std::memcpy(v.data(), &vs.decl[i + 1], 16);
                vs.constants.push_back({reg + c, v});
                i += 4;
            }
        }
    }
    vs.stream_stride[size_t(stream)] = std::max(vs.stream_stride[size_t(stream)], offset);
}

// pixel shader constants

uint32_t PackColor(const std::array<float, 4>& c) {
    auto q = [](float v) { return uint32_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return q(c[3]) << 24 | q(c[0]) << 16 | q(c[1]) << 8 | q(c[2]);
}

// PSC0Mapping and PSC1Mapping give each combiner stage the D3D constant its C0 and C1 read,
// PSFinalCombinerConstants does the same for the final combiner. 0xF leaves the literal in place.
void ApplyPixelConstants(State& s, uint32_t first, uint32_t count) {
    if (!s.ps) return;
    if(HasNativePixelCombiner(s)){
        const auto& bindings=s.ps->native_combiner->Description().constants;
        auto apply=[&](uint32_t& target,PixelConstantSource source){
            const auto index=uint32_t(source);
            if(index<8&&index>=first&&index<first+count)target=PackColor(s.psc[index]);
        };
        for(unsigned i=0;i<8;++i){apply(s.controls.combiner.c0[i],bindings.c0[i]);apply(s.controls.combiner.c1[i],bindings.c1[i]);}
        apply(s.controls.combiner.final0,bindings.final0);apply(s.controls.combiner.final1,bindings.final1);
        return;
    }
    const uint32_t* d = s.ps->def;
    uint32_t c0map = d[57], c1map = d[58], fmap = d[59];
    auto mine = [&](uint32_t m) { return m >= first && m < first + count && m < 8; };
    for (uint32_t i = 0; i < 8; i++) {
        uint32_t m0 = (c0map >> (i * 4)) & 0xF, m1 = (c1map >> (i * 4)) & 0xF;
        if (mine(m0)) s.controls.combiner.c0[i] = PackColor(s.psc[m0]);
        if (mine(m1)) s.controls.combiner.c1[i] = PackColor(s.psc[m1]);
    }
    uint32_t f0 = fmap & 0xF, f1 = (fmap >> 4) & 0xF;
    if (mine(f0)) s.controls.combiner.final0 = PackColor(s.psc[f0]);
    if (mine(f1)) s.controls.combiner.final1 = PackColor(s.psc[f1]);
}

}  // namespace gpu
