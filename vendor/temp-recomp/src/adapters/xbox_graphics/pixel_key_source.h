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
// Carried forward from runtime/xdk/pixel_key_source.h.
#pragma once
#include "../../render/native_graphics_backend.h"
#include "../../render/native_shader_state.h"
namespace xdk {
inline gpu::PixelControls ReadPixelControls(const gpu::State&s) {
    gpu::PixelControls out;out.shading=s.controls.shade_mode==0x1D00?gpu::ShadingMode::Flat:gpu::ShadingMode::Smooth;
    out.two_sided_lighting=s.rs[gpu::kRsTwoSidedLighting]!=0;
    for(unsigned i=0;i<4;++i)if(s.tss[i][gpu::kTssAlphaKill]==4)out.alpha_kill_mask|=1u<<i;
    return out;
}
namespace pixel_detail {
using namespace gpu;using State=::gpu::State;
// Retained source-key decoding,including unsupported/native-disabled fallbacks.
// Source words never enter the native key builder.
inline PixelKey SourcePixelKey(const State& s, const TexInfo tex[4]) {
    PixelKey k;
    std::memset(&k, 0, sizeof(k));
    for (int i = 0; i < 4; i++) {
        k.tex[i] = tex[i];
        if (s.fixed_pixel?s.fixed_pixel->Description().stages[i].alpha_kill:s.tss[size_t(i)][kTssAlphaKill] == 4) k.alphakill |= 1u << i;  // D3DTALPHAKILL_ENABLE
    }
    k.flat = s.controls.shade_mode == 0x1D00;  // D3DSHADE_FLAT
    k.two_sided = s.rs[kRsTwoSidedLighting] != 0;
    if (s.ps) {
        const uint32_t* d = s.ps->def;
        k.programmable = 1;
        if (HasNativePixelCombiner(s)) {
            k.native_combiner_key = s.ps->native_combiner->Key();
        } else {
            // D3DPIXELSHADERDEF dwords: alpha inputs 0, final 8 and 9, alpha outputs 26, rgb inputs 34, compare mode 42, rgb outputs 45, count 53, dot mapping 55, input texture 56
            k.count = d[53];
            for (int i = 0; i < 8; i++) {
                k.a_in[i] = d[i];
                k.a_out[i] = d[26 + i];
                k.rgb_in[i] = d[34 + i];
                k.rgb_out[i] = d[45 + i];
            }
            k.final_abcd = d[8];
            k.final_efg = d[9];
        }
        if(HasNativePixelCombiner(s)){
            for(unsigned i=0;i<4;++i)k.native_textures.operations[i]=s.ps->native_combiner->Description().adjust_texture_modes?ResolvePixelTextureOp(s.pixel_texture.operations[i],tex[i].kind!=kTexNone,tex[i].kind==kTexCube,tex[i].kind==kTex3D||tex[i].shadow):s.pixel_texture.operations[i];
            return k;
        }
        // The original library already published its conditional adjustment.
        // Hardware modes retain arithmetic even when a stage has no image.
        k.tex_modes=s.rs[kRsPsTextureModes]&0xfffffu;
        k.dot_mapping = d[55];
        k.input_texture = d[56];
        k.compare_mode = d[42];
        return k;
    }
    if(s.fixed_pixel){
        k.native_fixed_key=s.fixed_pixel->Key();
        for(unsigned i=0;i<4;++i){const auto& stage=s.fixed_pixel->Description().stages[i];if((s.fixed_pixel->Description().vertex_projects&&UsesProgrammableVertexShader(s))||stage.projected)k.proj|=1u<<i;if(stage.color.operation==FixedPixelOp::Disable)break;}
        return k;
    }
    // the console's stages divide by q; a vertex program's q is its own
    bool program = UsesProgrammableVertexShader(s);
    for (int i = 0; i < 4; i++) {
        const auto& t = s.tss[size_t(i)];
        uint32_t v[9] = {t[kTssColorOp], t[kTssColorArg1], t[kTssColorArg2], t[kTssColorArg0], t[kTssAlphaOp],
                         t[kTssAlphaArg1],  t[kTssAlphaArg2], t[kTssAlphaArg0], t[kTssResultArg]};
        std::memcpy(k.ff[i], v, sizeof(v));
        if (program || (t[kTssTextureTransformFlags] & 0x100)) k.proj |= 1u << i;  // D3DTTFF_PROJECTED
        if (t[kTssColorOp] <= 1) break;
    }
    return k;
}

} // namespace pixel_detail
class NativePixelSource final:public gpu::PixelSource {
    bool published_=false;
public:
    explicit NativePixelSource(bool published=false):published_(published) {}
    gpu::PixelKey Capture(const gpu::State&s,const gpu::TexInfo*textures)override {
        if(s.ps?gpu::HasNativePixelCombiner(s):bool(s.fixed_pixel))
            return gpu::MakePixelKey(s,textures,published_?s.pixel_controls:ReadPixelControls(s));
        return pixel_detail::SourcePixelKey(s,textures);
    }
};
} // namespace xdk
