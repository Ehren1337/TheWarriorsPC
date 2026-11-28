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
// Carried forward from runtime/xdk/inline_clear.h.
#pragma once
#include "../../render/native_graphics_state.h"
#include "../../render/floating_depth_clear.h"
#include <span>
#include <stdexcept>
namespace xdk {
struct InlineClearRequest {
    std::array<int32_t,4> rectangle{};
    uint32_t flags=0,color=0,stencil=0;
    float depth=0;
};
// Source clear registers share the existing compatibility readback storage.
// A trigger produces a native clear operation, not a draw or a CPU image copy.
class InlineClear {
    uint32_t known_=0;
    static uint32_t Bit(uint32_t m){return 1u<<((m-0x1d8c)/4);}
    static uint32_t Format(const gpu::Surface&s){
        if(s.format)return (s.format>>8)&255;
        // NativeImageSource owns this source-layout token on captured targets.
        if(s.storage.image.reader&&gpu::ValidSurfaceStorage(s.storage))
            return uint32_t(s.storage.image.layout_token);
        throw std::invalid_argument("Inline clear has no captured source format");
    }
public:
    void Reset(){known_=0;}
    static bool Method(uint32_t m){return m>=0x1d8c&&m<=0x1d9c&&!(m&3);}
    void Write(std::span<uint32_t>bank,uint32_t m,uint32_t value){
        if(!Method(m)||m==0x1d94||m/4>=bank.size())throw std::invalid_argument("Invalid inline clear register");
        bank[m/4]=value;known_|=Bit(m);
    }
    template<class Submit>
    void Apply(std::span<uint32_t> bank, uint32_t method, uint32_t value, bool primitive_active, Submit submit) {
        if (primitive_active) throw std::invalid_argument("Clear state changed during an active primitive");
        if (method == 0x1d94) submit(value);
        else Write(bank, method, value);
    }
    InlineClearRequest Plan(const gpu::State&s,std::span<const uint32_t>bank,uint32_t flags)const{
        if(flags&~0xf3u)throw std::invalid_argument("Unknown inline clear flags");
        InlineClearRequest out;out.flags=flags;if(!flags)return out;
        const uint32_t channels=flags&0xf0;
        if(channels&&channels!=0xf0)throw std::invalid_argument("Partial-channel raw clear not supported");
        const uint32_t need=Bit(0x1d98)|Bit(0x1d9c)|(channels?Bit(0x1d90):0)|((flags&3)?Bit(0x1d8c):0);
        if(bank.size()<=0x1d9c/4||(known_&need)!=need)throw std::invalid_argument("Incomplete inline clear parameters");
        const auto h=bank[0x1d98/4],v=bank[0x1d9c/4];
        out.rectangle={int32_t(h&65535),int32_t(v&65535),int32_t((h>>16)+1),int32_t((v>>16)+1)};
        if(out.rectangle[0]>=out.rectangle[2]||out.rectangle[1]>=out.rectangle[3])
            throw std::invalid_argument("Inverted inline clear rectangle");
        if(channels){
            const auto f=Format(s.rt);
            if(f!=0x06&&f!=0x12)throw std::invalid_argument("Unsupported inline clear color format");
            out.color=bank[0x1d90/4];
        }
        if(flags&3){
            const auto f=Format(s.zs),z=bank[0x1d8c/4];
            if(f==0x2a||f==0x2e){out.depth=float(z>>8)/16777215.f;out.stencil=z&255;}
            else if((f==0x2c||f==0x30)&&!(flags&2)){out.depth=float(z&65535)/65535.f;}
            else if(temp_recomp::IsF24Depth(f)){out.depth=temp_recomp::StoreF24DepthCode(z>>8);out.stencil=z&255;}
            else if(temp_recomp::IsFloat16Depth(f)&&!(flags&2)){out.depth=temp_recomp::DecodeF16DepthCode(uint16_t(z));}
            else throw std::invalid_argument("Unsupported inline clear depth/stencil format");
        }
        return out;
    }
};
} // namespace xdk
