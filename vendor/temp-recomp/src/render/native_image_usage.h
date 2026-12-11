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
// Carried forward from the project's bundled runtime/gpu/image_usage.h.
#pragma once
#include "native_graphics_state.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
namespace gpu {
// Every potentially sampling operation is retained,including dependent reads
// and alpha-kill. Non-sampling coordinate/clip/depth operations need no image.
// Fixed pipelines and unknown operation banks retain all bindings.
inline uint8_t NativeSampledImageStages(const State&s)noexcept{
    if (!HasNativePixelCombiner(s)) return 15;
    const auto& operations = s.pixel_texture.operations;
    const uint8_t kill_mask = s.fixed_pixel ? s.fixed_pixel->AlphaKillMask() : uint8_t(s.pixel_controls.alpha_kill_mask);
    // Local texture operations never require a sample from another stage.
    // Keep the dependency walk for the operation banks which can route samples.
    static_assert(uint8_t(PixelTextureOp::Zero) == 0 && uint8_t(PixelTextureOp::Project2D) == 1 &&
                  uint8_t(PixelTextureOp::Project3D) == 2 && uint8_t(PixelTextureOp::Cube) == 3 &&
                  uint8_t(PixelTextureOp::PassThrough) == 4 && uint8_t(PixelTextureOp::ClipPlane) == 5);
    const uint32_t operation_bytes = PixelTextureModeBytes(s.pixel_texture);
    constexpr uint32_t local_bias = (127 - uint8_t(PixelTextureOp::ClipPlane)) * 0x01010101u;
    if (PixelTextureModeBytesFit(operation_bytes, local_bias)) {
        // A local operation samples with either of its low two bits set,
        // except for pass-through and clip, which both have bit 2 set.
        const uint32_t sample_flags = (operation_bytes | (operation_bytes >> 1)) &
            ~(operation_bytes >> 2) & 0x01010101u;
        // Gather the four byte flags into stage bits 0 through 3.
        const uint8_t local_reads = uint8_t((sample_flags * 0x01020408u) >> 24);
        return local_reads & (s.ps->native_combiner->TextureInputs() | kill_mask);
    }
    if (!ValidPixelTextureModes(s.pixel_texture)) return 15;
    std::array<uint8_t,4>texture{},dot{};const auto&r=s.ps->native_combiner->Description().textures;
    auto source=[&](unsigned stage){return stage<4?texture[stage]:uint8_t(15);};
    for(unsigned i=0;i<4;++i){
        const auto op=operations[i];const uint8_t own=uint8_t(1u<<i),prior=source(r.stages[i].input_stage);
        switch(op){
        case PixelTextureOp::Zero:case PixelTextureOp::PassThrough:case PixelTextureOp::ClipPlane:break;
        case PixelTextureOp::Project2D:case PixelTextureOp::Project3D:case PixelTextureOp::Cube:texture[i]=own;break;
        case PixelTextureOp::Bump:case PixelTextureOp::BumpLuminance:case PixelTextureOp::DependentAR:case PixelTextureOp::DependentGB:texture[i]=own|prior;break;
        case PixelTextureOp::DotProduct:case PixelTextureOp::DotDepth:dot[i]=prior;break;
        case PixelTextureOp::Dot2D:if(i<1)return 15;dot[i]=prior;texture[i]=own|dot[i-1]|dot[i];break;
        case PixelTextureOp::ReflectDiffuse:if(i!=2)return 15;dot[i]=prior;texture[i]=own|dot[i-1]|dot[i]|source(r.stages[3].input_stage);break;
        case PixelTextureOp::ReflectSpecular:case PixelTextureOp::Dot3D:case PixelTextureOp::DotCube:if(i<2)return 15;dot[i]=prior;texture[i]=own|dot[i-2]|dot[i-1]|dot[i];break;
        case PixelTextureOp::ReflectConstantEye:if(i!=3)return 15;texture[i]=own|source(r.stages[1].input_stage)|source(r.stages[2].input_stage)|source(r.stages[3].input_stage);break;
        default:return 15;
        }
    }
    uint8_t mask=0;const auto used=s.ps->native_combiner->TextureInputs();
    for(unsigned i=0;i<4;++i){
        const bool kill = (kill_mask >> i) & 1;
        if((used>>i&1)||(kill&&PixelTextureSamples(operations[i])))mask|=texture[i];
    }
    return mask;
}
inline bool ElideNonSamplingImages(){
    static const bool enabled=[] {const char*v=std::getenv("TEMP_RECOMP_SHADER_IMAGE_USAGE");
        if(!v||!std::strcmp(v,"1"))return true;
        if(!std::strcmp(v,"0"))return false;
        throw std::invalid_argument("TEMP_RECOMP_SHADER_IMAGE_USAGE must be 0 or 1");}();
    return enabled;
}
} // namespace gpu
