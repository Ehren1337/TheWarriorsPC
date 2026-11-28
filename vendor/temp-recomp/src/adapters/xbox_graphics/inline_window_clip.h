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
// Carried forward from runtime/xdk/inline_window_clip.h.
#pragma once
#include "../../render/native_graphics_state.h"
#include <algorithm>
#include <span>
#include <stdexcept>

namespace xdk {

struct ScissorPublication {
    std::array<uint32_t,32>logical{};
    std::array<std::array<uint32_t,4>,8>bounds{};
    std::array<uint32_t,4>window{};
    uint32_t count=0,exclusive=0;
    bool single_window=false;
};

// Source-side window registers reuse the compatibility readback bank. Only
// native rectangles enter State; the existing union planner avoids overdraw.
class InlineWindowClip {
    uint32_t known_=0;
    bool pending_=false;
    static uint32_t Packed(uint32_t a,uint32_t b){return (a&0xfff)|((b&0xfff)<<16);}
public:
    void Reset(){known_=0;pending_=false;}
    void ActivateIfKnown(){if(known_==0x1ffff)pending_=true;}
    static bool Method(uint32_t m){return m==0x2b4||(m>=0x2c0&&m<=0x2fc&&!(m&3));}
    void Write(std::span<uint32_t>bank,uint32_t m,uint32_t value){
        if(!Method(m)||bank.size()<=0x2fc/4)throw std::invalid_argument("Invalid window clip register");
        if(m==0x2b4){
            if(value>1)throw std::invalid_argument("Invalid window clip type");
            bank[m/4]=value;known_|=1u<<16;
        }else{
            // A write replaces this axis for the selected slot and later slots.
            const auto first=(m-0x2c0)/4,end=first<8?8u:16u;
            std::fill(bank.begin()+m/4,bank.begin()+0x2c0/4+end,value);
            known_|=((1u<<end)-1)&~((1u<<first)-1);
        }
        pending_=true;
    }
    void Api(std::span<uint32_t>bank,const ScissorPublication&p,uint32_t width,uint32_t height){
        // Preserve the library's hardware window values for later partial raw
        // updates; ordinary API draws retain their existing logical rectangles.
        if(p.single_window){
            Write(bank,0x2b4,0);Write(bank,0x2c0,Packed(0,width));Write(bank,0x2e0,Packed(0,height));
        }else{
            Write(bank,0x2b4,p.exclusive!=0);
            for(unsigned i=0;i<p.count;++i){const auto&r=p.bounds[i];
                Write(bank,0x2c0+i*4,Packed(r[0],r[2]-1));Write(bank,0x2e0+i*4,Packed(r[1],r[3]-1));}
        }
        pending_=false;
    }
    void Publish(gpu::State&s,std::span<const uint32_t>bank){
        if(!pending_)return;
        if(known_!=0x1ffff||bank.size()<=0x2fc/4)throw std::invalid_argument("Incomplete window clip state");
        std::array<uint32_t,32>rects{};uint32_t count=0;
        for(unsigned i=0;i<8;++i){
            const auto x=bank[0x2c0/4+i],y=bank[0x2e0/4+i];
            const std::array<uint32_t,4>r={x&0xfff,y&0xfff,((x>>16)&0xfff)+1,((y>>16)&0xfff)+1};
            bool duplicate=false;
            for(unsigned n=0;n<count;++n)duplicate|=std::equal(r.begin(),r.end(),rects.begin()+n*4);
            if(!duplicate){std::copy(r.begin(),r.end(),rects.begin()+count*4);++count;}
        }
        auto set=[&](auto&to,const auto&value){if(to!=value){to=value;s.Mark(&to,sizeof(to));}};
        set(s.scissor_count,count);set(s.scissor_exclusive,bank[0x2b4/4]);
        for(unsigned i=0;i<count*4;++i)set(s.scissors[i],rects[i]);
        pending_=false;
    }
};
} // namespace xdk
