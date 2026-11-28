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
// Carried forward from runtime/xdk/inline_raster_state.h.
#pragma once
#include "pipeline_state.h"
#include <stdexcept>

namespace xdk {
// Producer-only effective hardware state. Raw enables must not overwrite the
// library's requested Z/W mode or its CPU render-state table. Only the final
// native pipeline enters queued snapshots; no new per-draw method bank.
class InlineRasterState {
    enum : uint32_t { Depth=1,Stencil=2,Fail=4,Cull=8 };
    uint32_t mask_=0,depth_=0,stencil_=0,fail_=0x1e00;
    uint32_t front_=0,face_=0,api_cull_=0;
    bool cull_=false,raw_cull_=false;
    static bool Front(uint32_t v){return v==0x900||v==0x901;}
    void ApiCull(uint32_t cull,uint32_t front){
        mask_|=Cull;api_cull_=cull;raw_cull_=false;
        cull_=cull!=0;front_=Front(front)?front:0;
        face_=cull_&&front_&&(cull==0x900||cull==0x901)?0x404+(cull!=front_):0;
    }
public:
    void Reset(){*this=InlineRasterState{};}
    static bool Method(uint32_t m){
        return m==0x308||m==0x30c||m==0x32c||m==0x370||m==0x39c||m==0x3a0;
    }
    void Write(uint32_t method,uint32_t value){
        // Refuse unsupported values before changing any retained state.
        switch(method){
        case 0x308:case 0x30c:case 0x32c:
            if(value>1)throw std::invalid_argument("Invalid inline raster enable");break;
        case 0x370:
            if(value!=0&&value!=0x1e00&&value!=0x1e01&&value!=0x1e02&&value!=0x1e03&&
               value!=0x150a&&value!=0x8507&&value!=0x8508)
                throw std::invalid_argument("Invalid inline stencil fail operation");break;
        case 0x39c:
            if(value!=0x404&&value!=0x405)throw std::invalid_argument("Unsupported inline cull face");break;
        case 0x3a0:
            if(!Front(value))throw std::invalid_argument("Invalid inline front winding");break;
        default:throw std::invalid_argument("Unknown inline raster method");
        }
        switch(method){
        case 0x30c:depth_=value;mask_|=Depth;break;
        case 0x32c:stencil_=value;mask_|=Stencil;break;
        case 0x370:fail_=value;mask_|=Fail;break;
        case 0x308:cull_=value!=0;mask_|=Cull;raw_cull_=true;break;
        case 0x39c:face_=value;mask_|=Cull;raw_cull_=true;break;
        case 0x3a0:front_=value;mask_|=Cull;raw_cull_=true;break;
        }
    }
    // Called after preceding packets are drained, before the API table write.
    // Original FrontFace re-emits CullMode using the requested CPU winding.
    void ApiWrite(uint32_t rs,uint32_t value,uint32_t requested_peer=0){
        switch(rs){
        case gpu::kRsZEnable:mask_&=~Depth;break;
        case gpu::kRsStencilEnable:mask_&=~Stencil;break;
        case gpu::kRsStencilFail:mask_&=~Fail;break;
        case gpu::kRsCullMode:ApiCull(value,requested_peer);break;
        case gpu::kRsFrontFace:ApiCull(requested_peer,value);break;
        }
    }
    void ApplyTo(PipelineKey& key)const{
        if(mask_&Depth)key[5]=depth_;
        if(mask_&Stencil)key[8]=stencil_;
        if(mask_&Fail)key[12]=fail_;
        if(mask_&Cull){
            if(!raw_cull_)key[15]=api_cull_;
            else{
                if(cull_&&(!front_||!face_))throw std::invalid_argument("Incomplete inline cull state");
                key[15]=!cull_?0:face_==0x404?front_:front_^1;
            }
        }
    }
    PipelineKey Apply(PipelineKey key)const{
        ApplyTo(key);
        return key;
    }
};
} // namespace xdk
