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
// Carried forward from runtime/xdk/surface_binding_record_3925.h.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <stdexcept>

namespace xdk {
struct SurfaceBindingRecord3925 {uint32_t data=0,format=0,size=0;};
inline uint32_t SurfacePitch3925(const SurfaceBindingRecord3925&r,uint8_t format_entry){
    if(r.size)return ((r.size>>24)+1)*64;
    const auto width=1u<<((r.format>>20)&15),format=(r.format>>8)&255;
    if(format==12)return width*2;
    if(format==14||format==15)return width*4;
    return ((format_entry&0x3c)*width)>>3;
}
// Complete supported color cases of the older surface encoder. Its original
// invalid-format fallthrough depends on the pointer value and is not a format.
inline uint32_t SurfaceFormat3925(uint32_t color,std::optional<uint32_t>depth,uint8_t color_entry){
    const auto format=(color>>8)&255;uint32_t value;bool linear=false;
    switch(format){
    case 3:value=1;break;case 5:value=3;break;case 6:value=8;break;case 7:value=4;break;
    case 0x11:value=3;linear=true;break;case 0x12:value=8;linear=true;break;
    case 0x13:value=9;linear=true;break;case 0x17:value=10;linear=true;break;
    case 0x1c:value=1;linear=true;break;case 0x1e:value=4;linear=true;break;
    default:throw std::invalid_argument("Unsupported older render-target color format");
    }
    value|=linear?0x100:((color&0xf00000)|0x2000)>>4|(color&0xf000000);
    if(depth){
        switch((*depth>>8)&255){
        case 0x2a:case 0x2b:case 0x2e:case 0x2f:return value|0x20;
        case 0x2c:case 0x2d:case 0x30:case 0x31:return value|0x10;
        default:throw std::invalid_argument("Unsupported older render-target depth format");
        }
    }
    return value|((color_entry&0x3c)==32?0x20:0x10);
}
inline uint32_t SurfaceSampleFormat3925(uint32_t multisample,bool display_target){
    if(!display_target||!(multisample&0x1000))return 0;
    return (multisample&15)>1?0x2000:0x1000;
}
struct SurfaceBindingRegisters3925 {
    std::array<uint32_t,3>binding{};uint32_t format=0;
};
inline SurfaceBindingRegisters3925 SurfaceRegisters3925(const SurfaceBindingRecord3925&color,
    const std::optional<SurfaceBindingRecord3925>&depth,uint8_t color_entry,uint8_t depth_entry,
    uint32_t multisample,bool display_target){
    const auto cp=SurfacePitch3925(color,color_entry),dp=depth?SurfacePitch3925(*depth,depth_entry):cp;
    return {{{cp&0xffffu|(dp<<16),color.data,depth?depth->data:0}},
        SurfaceFormat3925(color.format,depth?std::optional(depth->format):std::nullopt,color_entry)|
        SurfaceSampleFormat3925(multisample,display_target)};
}
} // namespace xdk
