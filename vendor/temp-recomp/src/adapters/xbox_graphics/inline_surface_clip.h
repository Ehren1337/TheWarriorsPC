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
// Carried forward from runtime/xdk/inline_surface_clip.h.
#pragma once
#include "../../render/native_graphics_state.h"
#include <span>
#include <stdexcept>

namespace xdk {
// Retain source axis words in the existing readback bank. Only decoded bounds
// enter queued native State; neither target allocation nor vertex transforms change.
class InlineSurfaceClip {
    uint8_t known_=0;
    bool pending_=false;
public:
    void Reset(){known_=0;pending_=false;}
    static bool Method(uint32_t m){return m==0x200||m==0x204;}
    void Write(std::span<uint32_t>bank,uint32_t m,uint32_t v){
        if(!Method(m)||bank.size()<=0x204/4)throw std::invalid_argument("Invalid surface clip register");
        bank[m/4]=v;known_|=uint8_t(1u<<((m-0x200)/4));pending_=true;
    }
    void ActivateIfKnown(){if(known_==3)pending_=true;}
    void Api(gpu::State&s,std::span<uint32_t>bank,const std::array<uint32_t,4>&window){
        Write(bank,0x200,(window[0]&0xffff)|(window[2]<<16));
        Write(bank,0x204,(window[1]&0xffff)|(window[3]<<16));pending_=false;
        if(s.surface_clip.enabled){s.surface_clip.enabled=false;s.Mark(&s.surface_clip,sizeof(s.surface_clip));}
    }
    void Publish(gpu::State&s,std::span<const uint32_t>bank){
        if(!pending_)return;
        if(known_!=3||bank.size()<=0x204/4)throw std::invalid_argument("Incomplete surface clip state");
        const auto x=bank[0x200/4],y=bank[0x204/4];
        const gpu::SurfaceClip value{x&0xffff,y&0xffff,x>>16,y>>16,true,s.surface_clip.samples};
        if(s.surface_clip!=value){s.surface_clip=value;s.Mark(&s.surface_clip,sizeof(s.surface_clip));}
        pending_=false;
    }
};
} // namespace xdk
