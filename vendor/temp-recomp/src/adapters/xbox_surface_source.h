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
// Carried forward from the project's bundled runtime/xdk/surface_source.h.
#pragma once
#include "../render/native_graphics_state.h"
#include "../render/xbox_texture_bridge.h"
#include "../runtime/guest_kernel_memory.h"
#include "../runtime/guest_memory.h"
#include "xbox_image_source.h"
namespace xdk {
class NativeSurfaceSource final:public gpu::SurfaceSource {
    NativeImageSource images_;
public:
    bool CaptureRequired(const gpu::Surface&source,gpu::Surface&out)const override{
        if(!source.header){out=source;return true;}
        gpu::TextureDesc d;if(!NativeImageSource::ReadContainer(source.header,d))return false;
        gpu::Surface captured=source;captured.header=0;
        captured.native={mem::VirtualFromPhysical(source.data),d.width,d.height,source.header};
        auto&storage=captured.storage;storage={};storage.image=images_.FromContainer(d,source.header,true);
        const auto&f=gpu::Format(d.format);auto&layout=storage.layout;layout.width=d.width;layout.height=d.height;layout.unit_bytes=uint8_t(f.compressed?f.bits:f.bits/8);
        if(f.compressed){layout.block_width=layout.block_height=4;layout.compatibility=d.format+1;layout.pitch=((d.width+3)/4)*f.bits;}
        else{layout.pitch=d.pitch;layout.order=d.linear?gpu::SurfaceMemoryOrder::Linear:gpu::SurfaceMemoryOrder::Morton;}
        storage.copy_bytes=gpu::LevelSize(d,0);storage.writable=1;storage.raw_only=storage.image.description.format==gpu::ImageFormat::Unknown;
        if(!gpu::ValidSurfaceDescription(captured.native)||!gpu::ValidSurfaceStorage(storage))return false;
        // Native depth has a format-specific publication path. It cannot
        // borrow the color mirror's four-byte linear rows.
        if (f.depth) { out = captured; return true; }
        // Target backing follows the SetRenderTarget-time identity,while upload
        // pixels above follow the current resource Data. Preserve that split.
        // Linear Xbox color and depth containers can use extra row padding.
        // Preserve their source pitch when the native readback writes pixels.
        const bool linear_mirror = d.linear && !d.cube && d.depth == 1 && layout.unit_bytes == 4 &&
            (d.format == 0x12 || d.format == 0x1e || d.format == 0x2e);
        const uint64_t natural_pitch = (uint64_t(d.width) * 4 + 63) & ~uint64_t(63);
        const uint64_t pitch = linear_mirror ? d.pitch : natural_pitch;
        if (pitch < uint64_t(d.width) * 4) return false;
        const bool packed = gpu::HasPackedColorMirror(storage);
        const uint64_t bytes = packed ? storage.copy_bytes : pitch * d.height;
        if (packed && bytes > 0x100000000ull - captured.native.identity) return false;
        storage.mirror_data=static_cast<uint8_t*>(kernel::HostPtr(captured.native.identity));
        storage.mirror_bytes=uint32_t(std::min<uint64_t>(bytes,0x100000000ull-captured.native.identity));
        storage.explicit_mirror_pitch = linear_mirror && (d.format == 0x2e || pitch != natural_pitch);
        out=captured;return true;
    }
    // Original inline target declarations have no D3DSurface header. Borrow
    // already-validated guest backing; no synthetic header or image allocation.
    static gpu::Surface CaptureInlineLinear(const gpu::TextureDesc&d,bool depth){
        if((depth?d.format!=0x2eu:(d.format!=0x12u&&d.format!=0x1eu))||!d.linear||d.cube||d.depth!=1||d.levels!=1||
           !d.width||!d.height||d.width>=16384||d.height>=16384||
           !d.data||(d.data&63)||d.pitch<uint64_t(d.width)*4||(d.pitch&63)||
           uint64_t(d.pitch)*d.height>UINT32_MAX||
           uint64_t(d.data)+uint64_t(d.pitch)*d.height>0x100000000ull)
            throw std::invalid_argument("Unsupported inline linear surface description");
        static const NativeImageSource images;
        gpu::Surface out;out.native={d.data,d.width,d.height,0};
        auto&storage=out.storage;
        storage.image=images.FromContainer(d,0);
        storage.layout.width=d.width;storage.layout.height=d.height;
        storage.layout.pitch=d.pitch;storage.layout.unit_bytes=4;
        storage.layout.order=gpu::SurfaceMemoryOrder::Linear;
        storage.copy_bytes=d.pitch*d.height;storage.writable=1;
        storage.mirror_data=static_cast<uint8_t*>(kernel::HostPtr(d.data));
        storage.mirror_bytes=storage.copy_bytes;storage.explicit_mirror_pitch=1;
        if(!gpu::ValidSurfaceDescription(out.native)||!gpu::ValidSurfaceStorage(storage))
            throw std::invalid_argument("Invalid inline linear surface capture");
        return out;
    }
    static gpu::TextureDesc DescribeInlineColor(const gpu::Surface&s){
        const auto&l=s.storage.layout;const auto&i=s.storage.image;
        if(s.header||!gpu::ValidSurfaceDescription(s.native)||s.native.resource||
           !gpu::ValidSurfaceStorage(s.storage)||i.description.format!=gpu::ImageFormat::Bgra8||
           i.description.shadow||s.storage.raw_only||!s.storage.writable||
           s.native.identity!=i.identity||s.native.width!=l.width||s.native.height!=l.height||
           l.order!=gpu::SurfaceMemoryOrder::Linear||l.unit_bytes!=4||
           !s.storage.explicit_mirror_pitch||s.storage.copy_bytes!=uint64_t(l.pitch)*l.height)
            throw std::invalid_argument("Inline color offset without a supported native layout");
        gpu::TextureDesc d;d.data=s.native.identity;d.width=l.width;d.height=l.height;
        const auto format=uint32_t(i.layout_token);
        if(format!=0x12&&format!=0x1e)throw std::invalid_argument("Unknown inline color source format");
        d.pitch=l.pitch;d.format=format;d.linear=true;return d;
    }
    static gpu::Surface CaptureInlineDepth(const gpu::TextureDesc&d){return CaptureInlineLinear(d,true);}
    static gpu::Surface CaptureInlineColor(const gpu::TextureDesc&d){return CaptureInlineLinear(d,false);}
    gpu::SurfaceDescription Capture(const gpu::Surface&source,const gpu::Surface&captured)const override{
        if(!captured.header)return {};
        uint32_t width,height;gpu::SurfaceSize(captured,width,height);
        // Do not substitute the header's current Data: the API state captured
        // Data earlier, and the reference target key deliberately uses it.
        gpu::SurfaceDescription d{mem::VirtualFromPhysical(source.data),width,height,source.header};
        return gpu::ValidSurfaceDescription(d)?d:gpu::SurfaceDescription{};
    }
};
} // namespace xdk
