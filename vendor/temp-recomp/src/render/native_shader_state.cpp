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
// Carried forward from the project's bundled runtime/gpu/shaders.cpp.
#include "native_shader_state.h"
#include "native_image.h"
#include "xbox_vertex_constants.h"
#include "vertex_assembly.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <stdexcept>
#include <cstdlib>
#include "image_content_hash.h"

#include "xbox_vertex_shader_hlsl.h"

// Keep single-TU consumers of this compatibility source working.
#if !TEMP_RECOMP_LINK_VERTEX_SHADER_HLSL
#include "xbox_vertex_shader_hlsl.cpp"
#include "xbox_fixed_vertex_hlsl.cpp"
#endif

#if !TEMP_RECOMP_LINK_PIXEL_SHADER_HLSL
#include "xbox_pixel_shader_hlsl.cpp"
#endif

namespace gpu {

using namespace shader_source;

uint64_t PaletteVersion::ContentHash() const {
    if (const auto cached = hash_.load(std::memory_order_relaxed)) return cached;
    if (const auto* shared = Shared(); shared && *shared) return (*shared)->ContentHash();
    const auto colours = Colours();
    uint32_t padded[256]{};
    if (!colours.empty()) std::memcpy(padded, colours.data(), colours.size_bytes());
    const auto value = Hash(padded, sizeof(padded));
    hash_.store(value, std::memory_order_relaxed);
    return value;
}

uint64_t HashImageContent(const void*p,size_t n) {
    static const bool native=[] {
        const char*v=std::getenv("TEMP_RECOMP_IMAGE_CONTENT_HASH");
        if(!v||!std::strcmp(v,"native"))return true;
        if(!std::strcmp(v,"reference"))return false;
        throw std::invalid_argument("TEMP_RECOMP_IMAGE_CONTENT_HASH must be native or reference");
    }();
    return native ? temp_recomp::ImageContentHash(p, n) : Hash(p, n);
}

PixelKey MakePixelKey(const State& s,const TexInfo tex[4],const PixelControls& controls) {
    PixelKey k;std::memset(&k,0,sizeof(k));
    std::memcpy(k.tex, tex, sizeof(k.tex));
    k.alphakill = s.fixed_pixel ? s.fixed_pixel->AlphaKillMask() : controls.alpha_kill_mask & 15;
    k.flat=controls.shading==ShadingMode::Flat;k.two_sided=controls.two_sided_lighting!=0;
    if(s.ps){
        if(!HasNativePixelCombiner(s))throw std::invalid_argument("Native pixel combiner missing; supply a native program or source adapter");
        k.programmable=1;k.native_combiner_key=s.ps->native_combiner->Key();
        for(unsigned i=0;i<4;++i)k.native_textures.operations[i]=s.ps->native_combiner->Description().adjust_texture_modes?ResolvePixelTextureOp(s.pixel_texture.operations[i],tex[i].kind!=kTexNone,tex[i].kind==kTexCube,tex[i].kind==kTex3D||tex[i].shadow):s.pixel_texture.operations[i];
        return k;
    }
    const auto* program=NativeFixedPixelProgram(s);k.native_fixed_key=program->Key();
    k.proj = program->ProjectionMask(UsesProgrammableVertexShader(s));
    return k;
}

FixedKey MakeFixedKey(const State& s,const FixedVertexControls& controls) {
    FixedKey f;
    if(controls.lighting) {
        f.light=1|(controls.specular?2:0)|(controls.local_viewer?4:0)|(controls.normalize_normals?8:0);
        f.light|=(uint32_t(controls.diffuse)&3)<<8|(uint32_t(controls.specular_material)&3)<<10|
                 (uint32_t(controls.ambient_material)&3)<<12|(uint32_t(controls.emissive)&3)<<14;
        for(unsigned i=0;i<8;++i)if((s.light_enable>>i)&1) {
            const auto type=s.lights[i].type;
            const uint32_t code=type==LightType::Point?1:type==LightType::Spot?2:type==LightType::Directional?3:0;
            f.types|=code<<(i*2);
        }
    }
    for(unsigned t=0;t<4;++t) {
        const auto&tc=controls.texture[t];const uint32_t set=tc.set&3;
        uint32_t size=tc.input_components;
        if(HasNativeVertexLayout(s)) {
            size=StorageOf(s.vs->native_layout->Description().inputs[9+set].type).components;
            if(!size)size=2;
        }
        f.tex[t]=set|(uint32_t(tc.generation)&7)<<4|(tc.transform_components&7)<<8|(tc.projected?0x800:0)|size<<12;
    }
    // Vertex blending moves untransformed vertices only; screen space ones keep the key they always had.
    if(controls.vertex_blend&&!(HasNativeVertexLayout(s)&&s.vs->native_layout->Description().pretransformed)) {
        if(controls.vertex_blend>6)throw std::invalid_argument("Unsupported fixed function vertex blend mode");
        f.light|=controls.vertex_blend<<16;
    }
    return f;
}

}  // namespace gpu
