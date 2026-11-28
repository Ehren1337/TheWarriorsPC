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
// Carried forward from runtime/xdk/pixel_container_record_3925.h.
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace xdk {
struct PixelContainerRequest3925 {
    uint32_t width, height, depth, levels, format, pitch;
    bool render_target=false, cube=false, border=false;
};
struct PixelContainerRecord3925 {uint32_t format, size, bytes;};
inline uint32_t LinearPixelFormat3925(uint32_t format) {
    switch(format) {
        case 2:return 0x10;case 3:return 0x1c;case 5:return 0x11;
        case 6:return 0x12;case 7:return 0x1e;case 0x2a:return 0x2e;
        case 0x2b:return 0x2f;case 0x2c:return 0x30;case 0x2d:return 0x31;
        default:return format;
    }
}
// The format entry and pitch choices come from the recognized source library.
// They are borrowed data, not copied library bytes or a later-build table.
inline uint32_t FramebufferPitch3925(uint32_t width,uint8_t entry,std::span<const uint32_t> choices) {
    const uint32_t bits=entry&0x3c;
    if(!width||width>4096||!bits||choices.size()!=16)
        throw std::invalid_argument("Unsupported older framebuffer pitch input");
    const uint32_t row=(width*bits)>>3,pitch=(row+63)&~63u;
    if(!pitch)throw std::invalid_argument("Empty older framebuffer row");
    for(uint32_t choice:choices)if(pitch<=choice)return choice;
    return pitch;
}
inline PixelContainerRecord3925 BuildPixelContainer3925(PixelContainerRequest3925 r,uint8_t entry) {
    const uint32_t bits=entry&0x3c;
    if(!r.width||!r.height||!r.depth||r.format>255||!bits||r.levels>15)
        throw std::invalid_argument("Unsupported older pixel-container input");
    const bool block=r.format==12||r.format==14||r.format==15;
    const bool swizzled=(entry&1)||block;
    uint32_t x=0,y=0,z=0,size=0;
    uint64_t bytes=0;
    if(!swizzled) {
        if(r.width>4096||r.height>4096)
            throw std::invalid_argument("Older linear surface extent does not fit");
        if(!r.levels)r.levels=1;
        if(!r.pitch)r.pitch=(((r.width*bits)>>3)+63)&~63u;
        if(!r.pitch||(r.pitch&63)||r.pitch>16384||r.pitch<((r.width*bits)>>3))
            throw std::invalid_argument("Older linear surface pitch does not fit");
        bytes=uint64_t(r.height)*r.pitch;
        size=(r.width-1)|((r.height-1)<<12)|((r.pitch/64-1)<<24);
    } else {
        if(!std::has_single_bit(r.width)||!std::has_single_bit(r.height)||!std::has_single_bit(r.depth))
            throw std::invalid_argument("Older swizzled extents must be powers of two");
        x=std::countr_zero(r.width);y=std::countr_zero(r.height);z=std::countr_zero(r.depth);
        if(x>15||y>15||z>15)throw std::invalid_argument("Older swizzled exponent does not fit");
        if(!r.levels)r.levels=std::max({x,y,z})+1;
        if(r.levels>15)throw std::invalid_argument("Older mip count does not fit");
        auto mx=x,my=y,mz=z;const uint32_t minimum=block?2:0;
        for(uint32_t level=0;level<r.levels;++level) {
            const auto shift=std::max(mx,minimum)+std::max(my,minimum)+mz;
            if(shift>=32)throw std::invalid_argument("Older mip size overflows");
            bytes+=((uint64_t(1)<<shift)*bits)>>3;
            if(mx)--mx;if(my)--my;if(mz)--mz;
        }
        if(r.cube)bytes=((bytes+127)&~uint64_t(127))*6;
    }
    if(!r.levels||r.levels>15||bytes>UINT32_MAX)
        throw std::invalid_argument("Older pixel-container record overflows");
    const uint32_t format=(z<<28)|(y<<24)|(x<<20)|(r.levels<<16)|(r.format<<8)|
        ((r.border?3u:2u)<<4)|(r.render_target?2u:1u)|(r.cube?4u:0u)|8u;
    return {format,size,uint32_t(bytes)};
}
inline std::array<uint32_t,6> SurfaceRecord3925(uint32_t format,uint32_t size,uint32_t data) {
    return {0x01050001u,data&0x03ffffffu,0,format,size,0};
}
}
