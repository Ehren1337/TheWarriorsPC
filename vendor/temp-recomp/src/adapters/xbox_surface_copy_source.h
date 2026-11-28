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
// Carried forward from the project's bundled runtime/xdk/surface_copy_source.h.
#pragma once
#include "../render/native_surface_copy_types.h"
#include "../render/native_graphics_state.h"
#include "../render/xbox_texture_bridge.h"
#include "../runtime/guest_kernel_memory.h"
#include "../render/surface_copy.h"
namespace xdk {
class NativeSurfaceCopySource final:public gpu::SurfaceCopySource {
    static bool Views(const gpu::Surface&src,const gpu::Surface&dst,temp_recomp::CopyReadView&read,temp_recomp::CopyWriteView&write,uint32_t&identity){
        gpu::TextureDesc a,b;if(!gpu::DescribeSurface(src,a)||!gpu::DescribeSurface(dst,b))return false;
        auto layout=[](const gpu::TextureDesc&d){const auto&f=gpu::Format(d.format);temp_recomp::CopyMemoryLayout view;
            view.width=d.width;view.height=d.height;view.unit_bytes=f.compressed?f.bits:f.bits/8;
            if(f.compressed){view.block_width=view.block_height=4;view.compatibility=d.format+1;view.pitch=((d.width+3)/4)*f.bits;}
            else{view.pitch=d.pitch;view.order=d.linear?temp_recomp::CopyLayout::Linear:temp_recomp::CopyLayout::Morton;}return view;};
        auto al=layout(a),bl=layout(b);uint64_t an=gpu::LevelSize(a,0),bn=gpu::LevelSize(b,0);
        if(!an||!bn||uint64_t(a.data)+an>0x100000000ull||uint64_t(b.data)+bn>0x100000000ull)return false;
        read={al,{static_cast<const uint8_t*>(kernel::HostPtr(a.data)),size_t(an)}};write={bl,{static_cast<uint8_t*>(kernel::HostPtr(b.data)),size_t(bn)}};identity=b.data;
        return temp_recomp::CanCopySurfacePixels(read,write);
    }
public:
    bool CanCopy(const gpu::Surface&a,const gpu::Surface&b)const override{temp_recomp::CopyReadView read;temp_recomp::CopyWriteView write;uint32_t id;return Views(a,b,read,write,id);}
    bool Copy(const gpu::Surface&a,const gpu::Surface&b,gpu::CopyRegions regions)override{
        temp_recomp::CopyReadView read;temp_recomp::CopyWriteView write;uint32_t id;
        if(!Views(a,b,read,write,id)||!temp_recomp::CopySurfacePixels(read,write,regions))return false;
        gpu::MarkDirtyData(id);return true;
    }
};
} // namespace xdk
