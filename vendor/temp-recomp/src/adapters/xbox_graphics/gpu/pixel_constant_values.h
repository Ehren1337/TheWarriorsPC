// Native packed-colour input routing. No console tokens,addresses or GPU API.
#pragma once
#include "gpu/draw_controls.h"
#include "gpu/pixel_texture.h"
#include <span>
namespace gpu {
inline uint32_t ApplyPackedPixelConstantColors(DrawControls::CombinerColors&colors,const PixelConstantBindings&bindings,uint32_t first,std::span<const uint32_t>values){
    if(values.empty())return 0;
    if(first>=16||values.size()>16-first)throw std::invalid_argument("Invalid native packed pixel constant range");
    uint32_t mask=0;
    auto apply=[&](uint32_t&target,PixelConstantSource source,unsigned bit){
        const auto index=uint32_t(source);
        if(index<8&&index>=first&&index-first<values.size()){target=values[index-first];mask|=1u<<bit;}
    };
    for(unsigned i=0;i<8;++i){apply(colors.c0[i],bindings.c0[i],i);apply(colors.c1[i],bindings.c1[i],i+8);}
    apply(colors.final0,bindings.final0,16);apply(colors.final1,bindings.final1,17);return mask;
}
} // namespace gpu
