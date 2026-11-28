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
// Carried forward from runtime/xdk/framebuffer_record_3925.h.
#pragma once
#include "pixel_container_record_3925.h"

namespace xdk {
struct FramebufferLayout3925 {
    static constexpr uint32_t device_bytes=0x2b90,color_allocation=0x2144,
        scanout_allocation=0x2148,buffer_count=0x214c,colors=0x2150,
        depth_allocation=0x2198,depth=0x219c,width=0x21b4,height=0x21b8,
        interval=0x2b64,multisample_state=134;
};
// IO supplies actual allocation,source format data,CPU writes,tile ownership and
// bounded submission space. Failure leaves the same partial CPU initialization
// for the caller's teardown; successful operations are never fabricated here.
template<class IO>
uint32_t InitializeFramebuffer3925(uint32_t device,uint32_t render_states,
                                  const std::array<uint32_t,13>&pp,IO&io) {
    const auto width=pp[0],height=pp[1],backs=std::max(pp[3],1u);
    if(uint64_t(device)+FramebufferLayout3925::device_bytes>0x100000000ull||
       uint64_t(render_states)+144*4>0x100000000ull)
        throw std::invalid_argument("Older framebuffer CPU address overflows");
    uint32_t multisample=pp[4]&0xffffu;
    const uint32_t mode=multisample&0x3000u;
    if(!mode)multisample=0x11;
    const auto scale_x=(multisample>>4)&15u,scale_y=multisample&15u;
    if(!width||!height||width>4096||height>4096||backs>2||!scale_x||!scale_y||
       uint64_t(width)*scale_x>4096||uint64_t(height)*scale_y>4096)
        throw std::invalid_argument("Unsupported older framebuffer request");
    const auto color_format=LinearPixelFormat3925(pp[2]),depth_format=LinearPixelFormat3925(pp[9]);
    const auto scaled_width=width*scale_x,scaled_height=height*scale_y;
    auto container=[&](uint32_t w,uint32_t h,uint32_t format,bool tiled) {
        const auto entry=io.FormatEntry(format);
        if((entry&1)||format==12||format==14||format==15)
            throw std::invalid_argument("Older framebuffer requires a linear source format");
        const auto pitch=tiled?FramebufferPitch3925(w,entry,io.PitchChoices()):0;
        return BuildPixelContainer3925({w,h,1,1,format,pitch,true,false,false},entry);
    };
    const auto render=container(scaled_width,scaled_height,color_format,true);
    const auto depth=pp[8]?container(scaled_width,scaled_height,depth_format,true):PixelContainerRecord3925{};
    const auto scanout=mode?container(width,height,color_format,false):PixelContainerRecord3925{};
    auto aligned=[](uint64_t n){if(n>UINT32_MAX-0x3fffu)throw std::invalid_argument("Older framebuffer allocation overflows");return uint32_t((n+0x3fff)&~uint64_t(0x3fff));};
    const uint32_t render_count=mode?1:backs+1;
    const auto render_bytes=aligned(uint64_t(render_count)*render.bytes),depth_bytes=pp[8]?aligned(depth.bytes):0;
    if(uint64_t(scanout.bytes)*backs>UINT32_MAX)throw std::invalid_argument("Older scanout allocation overflows");
    auto write=[&](uint32_t offset,uint32_t value){io.Write(device+offset,value);};
    auto surface=[&](uint32_t offset,const PixelContainerRecord3925&r,uint32_t data) {
        const auto record=SurfaceRecord3925(r.format,r.size,data);
        for(unsigned i=0;i<record.size();++i)write(offset+i*4,record[i]);
    };
    write(FramebufferLayout3925::interval,pp[12]);write(FramebufferLayout3925::height,height);
    write(FramebufferLayout3925::buffer_count,backs+1);write(FramebufferLayout3925::width,width);
    io.Write(render_states+FramebufferLayout3925::multisample_state*4,multisample);
    const auto color=io.Allocate(render_bytes,0,0x03ffb000,0x4000,0x404);
    if(!color)return 0x8007000e;
    write(FramebufferLayout3925::color_allocation,color);
    for(uint32_t i=0;i<render_count;++i)surface(FramebufferLayout3925::colors+i*24,render,color+i*render.bytes);
    if(scaled_width!=1920)io.SetTile(0,std::array<uint32_t,6>{0,color,render_bytes,((render.size>>24)+1)*64,0,0});
    if(pp[8]) {
        const auto data=io.Allocate(depth_bytes,0,0x03ffb000,0x4000,0x404);
        if(!data)return 0x8007000e;
        write(FramebufferLayout3925::depth_allocation,data);surface(FramebufferLayout3925::depth,depth,data);
        if(scaled_width!=1920)io.SetTile(1,std::array<uint32_t,6>{
            (io.FormatEntry(depth_format)&0x3c)==32?0x84000001u:0x80000001u,
            data,depth_bytes,((depth.size>>24)+1)*64,0,0});
    }
    if(mode) {
        const auto data=io.Allocate(scanout.bytes*backs,0,0x03ffb000,0x4000,0x404);
        if(!data)return 0x8007000e;
        write(FramebufferLayout3925::scanout_allocation,data);
        for(uint32_t i=0;i<backs;++i)surface(FramebufferLayout3925::colors+(i+1)*24,scanout,data+i*scanout.bytes);
    }
    const auto push=io.ReservePush(device);
    io.Write(push,0x000c0120);io.Write(push+4,0);io.Write(push+8,1);io.Write(push+12,mode?2:backs+1);
    write(0,push+16);
    return 0;
}

// Drop tile owners before freeing their storage. Each field is cleared only
// after the corresponding allocation has been handed to the real allocator.
template<class IO>
void ReleaseFramebufferStorage3925(uint32_t device, IO& io) {
    for (uint32_t slot : {0u, 1u}) io.SetTile(slot, {});
    for (uint32_t field : {FramebufferLayout3925::color_allocation,
                           FramebufferLayout3925::scanout_allocation,
                           FramebufferLayout3925::depth_allocation}) {
        const uint32_t address = device + field;
        if (const auto allocation = io.Read(address)) {
            io.Free(allocation);
            io.Write(address, 0);
        }
    }
}

} // namespace xdk
