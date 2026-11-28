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
// Carried forward from runtime/xdk/pixel_combiner_source.h.
#pragma once
#include "../../render/xbox_pixel_combiner.h"
#include "../../render/native_graphics_state.h"
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <span>
#include <stdexcept>
namespace xdk {
inline gpu::PixelTextureModes DecodePixelTextureModes(uint32_t word){
    using O=gpu::PixelTextureOp;
    constexpr O modes[32]{O::Zero,O::Project2D,O::Project3D,O::Cube,O::PassThrough,O::ClipPlane,O::Bump,O::BumpLuminance,O::Unsupported,O::Dot2D,O::DotDepth,O::ReflectDiffuse,O::ReflectSpecular,O::Dot3D,O::DotCube,O::DependentAR,O::DependentGB,O::DotProduct,O::ReflectConstantEye,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported,O::Unsupported};
    gpu::PixelTextureModes out;for(unsigned i=0;i<4;++i)out.operations[i]=modes[(word>>(5*i))&31];return out;
}
inline gpu::PixelTextureRouting DecodePixelTextureRouting(std::span<const uint32_t> words){
    if(words.size()<60)throw std::invalid_argument("Short source pixel definition");
    gpu::PixelTextureRouting out;
    for(unsigned i=0;i<4;++i){auto& route=out.stages[i];
        unsigned mapping=i?((words[55]>>(4*(i-1)))&15):0;
        route.mapping=mapping<=3?gpu::PixelDotMapping(mapping):gpu::PixelDotMapping::Unsigned;
        route.input_stage=i==1?0:uint8_t((words[56]>>(i==2?16:20))&15);
        for(unsigned j=0;j<4;++j)route.clip[j]=gpu::PixelClipSign((words[42]>>(4*i+j))&1);
    }
    return out;
}
inline gpu::PixelConstantBindings DecodePixelConstantBindings(std::span<const uint32_t> words){
    if(words.size()<60)throw std::invalid_argument("Short source pixel definition");
    auto source=[](uint32_t n){n&=15;return n<8?gpu::PixelConstantSource(n):gpu::PixelConstantSource::Literal;};
    gpu::PixelConstantBindings out;for(unsigned i=0;i<8;++i){out.c0[i]=source(words[57]>>(4*i));out.c1[i]=source(words[58]>>(4*i));}
    out.final0=source(words[59]);out.final1=source(words[59]>>4);return out;
}
inline gpu::CombinerInput DecodeCombinerInput(uint32_t value){
    using R=gpu::CombinerRegister;
    constexpr R names[16]{R::Zero,R::Constant0,R::Constant1,R::Fog,R::Diffuse,R::Specular,R::Zero,R::Zero,R::Texture0,R::Texture1,R::Texture2,R::Texture3,R::Temporary0,R::Temporary1,R::Sum,R::Product};
    return {names[value&15],gpu::CombinerMapping((value>>5)&7),bool(value&16)};
}
inline gpu::CombinerLane DecodeCombinerLane(uint32_t inputs,uint32_t output){
    using D=gpu::CombinerDestination;using M=gpu::CombinerScale;
    constexpr D names[16]{D::Discard,D::Discard,D::Discard,D::Discard,D::Diffuse,D::Specular,D::Discard,D::Discard,D::Texture0,D::Texture1,D::Texture2,D::Texture3,D::Temporary0,D::Temporary1,D::Discard,D::Discard};
    gpu::CombinerLane lane;
    for(unsigned i=0;i<4;++i)lane.inputs[i]=DecodeCombinerInput(inputs>>(24-8*i));
    lane.cd=names[output&15];lane.ab=names[(output>>4)&15];lane.sum=names[(output>>8)&15];
    const unsigned flags=output>>12;lane.dot_cd=flags&1;lane.dot_ab=flags&2;lane.mux=flags&4;lane.cd_blue_alpha=flags&64;lane.ab_blue_alpha=flags&128;
    switch(flags&56){case 8:lane.mapping=M::BiasHalf;break;case 16:lane.mapping=M::Double;break;case 24:lane.mapping=M::BiasHalfDouble;break;case 32:lane.mapping=M::Quadruple;break;case 48:lane.mapping=M::Half;break;default:break;}
    return lane;
}
inline gpu::PixelCombinerDescription DecodePixelCombiner(std::span<const uint32_t> words,bool published_modes=false){
    if(words.size()<60)throw std::invalid_argument("Short source pixel definition");
    gpu::PixelCombinerDescription p;p.adjust_texture_modes=!published_modes&&(words[59]&0x100u);p.stage_count=uint8_t(std::min(words[53]&255,8u));
    p.mux_high_bit=words[53]&256;p.unique_constant0=words[53]&4096;p.unique_constant1=words[53]&65536;
    for(unsigned i=0;i<p.stage_count;++i){p.stages[i].rgb=DecodeCombinerLane(words[34+i],words[45+i]);p.stages[i].alpha=DecodeCombinerLane(words[i],words[26+i]);}
    p.final.enabled=words[8]||words[9];
    for(unsigned i=0;i<4;++i)p.final.inputs[i]=DecodeCombinerInput(words[8]>>(24-8*i));
    for(unsigned i=0;i<3;++i)p.final.inputs[4+i]=DecodeCombinerInput(words[9]>>(24-8*i));
    p.final.clamp_sum=words[9]&128;p.final.invert_specular=words[9]&64;p.final.invert_temporary=words[9]&32;
    p.textures=DecodePixelTextureRouting(words);
    p.constants=DecodePixelConstantBindings(words);
    return p;
}
inline void CaptureNativePixelCombiner(gpu::PixelShader& shader,bool supported){
    static const bool requested=[] {const char* value=std::getenv("TEMP_RECOMP_NATIVE_PIXEL_COMBINERS");return !value||std::strcmp(value,"1")==0;}();
    if(supported&&requested)shader.native_combiner=gpu::CreateNativePixelCombiner(DecodePixelCombiner(shader.def));
}
} // namespace xdk
