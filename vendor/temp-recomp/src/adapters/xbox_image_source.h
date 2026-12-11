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
// Carried forward from the project's bundled runtime/xdk/image_source.h.
#pragma once
#include "../render/native_image.h"
#include "../render/floating_depth_clear.h"
#include "../render/xbox_texture_bridge.h"
#include "../render/xbox_shader_hash.h"
#include "../runtime/guest_kernel_memory.h"
#include "../runtime/guest_memory.h"
#include "../render/image_rows.h"
#include "../render/encoded_image_reader.h"
#include "../render/xbox_encoded_image.h"
#include "../render/xbox_encoded_texture_extent.h"
#include <algorithm>
#include <cstdio>
namespace xdk {
class NativeImageSource final : public gpu::ImageSource, public temp_recomp::EncodedImageReader,
                                public gpu::DirectGuestImageSignature {
    static gpu::TextureDesc Source(const gpu::ImageView&v){
        gpu::TextureDesc d;d.data=v.identity;d.format=uint32_t(v.layout_token);d.pitch=uint32_t(v.layout_token>>32);
        d.width=v.description.width;d.height=v.description.height;d.depth=v.description.depth;d.levels=v.description.levels;
        d.cube=v.description.flags&gpu::ImageCube;d.linear=v.description.flags&gpu::ImageRectCoordinates;return d;
    }
    static std::optional<temp_recomp::XboxEncodedImage> InspectEncoded(
        const gpu::ImageView& v, const uint32_t* palette) {
        if (!gpu::ValidImageDescription(v) || v.description.format != gpu::ImageFormat::Bgra8 ||
            v.description.shadow || v.description.signed_channels) return std::nullopt;
        return temp_recomp::XboxEncodedImage::Inspect(Source(v), v.bytes, palette);
    }
public:
    static bool ReadContainer(uint32_t resource,gpu::TextureDesc&d){
        using namespace gpu;if(!resource||resource>UINT32_MAX-19)return false;
        std::array<uint32_t,5>h;std::memcpy(h.data(),kernel::HostPtr(resource),sizeof(h));
        const uint32_t type=h[0]&0x70000;if(type!=0x40000&&type!=0x50000)return false;
        d={};d.data=mem::VirtualFromPhysical(h[1]);d.format=(h[3]>>8)&255;d.cube=h[3]&4;d.levels=std::max((h[3]>>16)&15,1u);const auto&f=Format(d.format);
        if(h[4]){d.width=(h[4]&4095)+1;d.height=((h[4]>>12)&4095)+1;d.pitch=((h[4]>>24)+1)*64;d.levels=1;d.linear=true;}
        else{d.width=1u<<((h[3]>>20)&15);d.height=1u<<((h[3]>>24)&15);d.depth=((h[3]>>4)&15)==3?1u<<((h[3]>>28)&15):1;d.linear=!f.swizzled&&!f.compressed;d.pitch=d.width*f.bits/8;}
        return true;
    }
    gpu::ImageView FromContainer(const gpu::TextureDesc&d,uint32_t resource,bool raw=false)const{
        using namespace gpu;const auto&f=Format(d.format);if(f.host==Host::None&&!raw)return {};
        const auto bytes = temp_recomp::XboxEncodedTextureBytes(d, f);
        if (!bytes || uint64_t(d.data) + bytes > UINT64_C(0x100000000)) return {};
        const auto host=HostStorage(d,f);ImageView v;v.description={d.width,d.height,d.depth,d.levels,
            f.host==Host::None?ImageFormat::Unknown:host==Host::BC1?ImageFormat::BC1:host==Host::BC2?ImageFormat::BC2:host==Host::BC3?ImageFormat::BC3:host==Host::R32F?ImageFormat::R32Float:ImageFormat::Bgra8,
            uint8_t((d.cube?ImageCube:0)|(d.linear?ImageRectCoordinates:0)|(d.format==0x0b?ImagePalette:0)|
                    (OpaqueColorFormat(d.format)?ImageOpaqueAlpha:0)),uint8_t(f.depth?(temp_recomp::IsF24Depth(d.format)?kF24ShadowDepth:(d.format==0x2c||d.format==0x30)?2:1):0),0};
        v.identity=d.data;v.resource=resource;v.bytes={static_cast<const uint8_t*>(kernel::HostPtr(d.data)),size_t(bytes)};v.layout_token=uint64_t(d.pitch)<<32|d.format;v.reader=this;
        if(raw&&f.host==Host::None)return v;
        return ValidImage(v)&&!v.bytes.empty()?v:ImageView{};
    }
    gpu::ImageView Capture(uint32_t resource)override{gpu::TextureDesc d;return ReadContainer(resource,d)?FromContainer(d,resource):gpu::ImageView{};}
    std::string Debug(const gpu::ImageView&v,bool&zero)const override{
        const auto d=Source(v);uint32_t zeros=0;
        for(uint32_t l=0;l<d.levels;++l){auto*p=v.bytes.data()+gpu::LevelOffset(d,l);
            if(std::all_of(p,p+gpu::LevelSize(d,l),[](uint8_t x){return x==0;}))++zeros;}
        zero=zeros==d.levels;char text[160];std::snprintf(text,sizeof(text),"fmt %X %s %ux%u levels %u: %u guest bytes, %u of the levels all zero, level 0 begins",d.format,gpu::Format(d.format).name,d.width,d.height,d.levels,gpu::TotalSize(d),zeros);
        std::string result=text;for(uint32_t i=0;i<std::min(16u,gpu::LevelSize(d,0));++i){std::snprintf(text,sizeof(text)," %02X",v.bytes[i]);result+=text;}return result;
    }
    gpu::ImageSignature Signature(const gpu::ImageView&v)const override{
        // Retain the exact reference sample locations, seed chain and dirty epoch.
        const uint32_t total=uint32_t(v.bytes.size());uint64_t hash=gpu::Hash(&total,sizeof(total));
        constexpr uint32_t whole=65536,samples=64,chunk=64;
        if(total<=whole)hash=gpu::Hash(v.bytes.data(),total,hash);
        else for(uint32_t i=0;i<samples;++i)hash=gpu::Hash(v.bytes.data()+uint64_t(total-chunk)*i/(samples-1),chunk,hash);
        return {hash^gpu::DirtyEpoch(v.identity),total<=whole?total:samples*chunk};
    }
    bool EncodedLevel(const gpu::ImageView& v, uint32_t face, uint32_t level,
                      const uint32_t* palette, temp_recomp::GpuImageInput& out) const override {
        const auto image = InspectEncoded(v, palette);
        return image && image->Level(face, level, out);
    }
    bool Level(const gpu::ImageView&v,uint32_t face,uint32_t level,const uint32_t*palette,bool direct,
               std::vector<uint8_t>&scratch,temp_recomp::ImageRows&rows,bool&borrowed)const override{
        const auto d=Source(v);if(face>=(d.cube?6u:1u)||level>=d.levels)return false;
        const auto signs=v.description.format==gpu::ImageFormat::Bgra8?v.description.signed_channels:uint8_t(0);
        borrowed=direct&&!signs&&gpu::BorrowTextureLevel(d,level,face,v.bytes,rows);
        if(!borrowed){uint32_t pitch;gpu::DecodeLevel(d,level,face,v.bytes.data(),palette,scratch,pitch);
            if(signs){
                const uint32_t flip=(signs&gpu::ImageSignedBlue?0x80u:0)|(signs&gpu::ImageSignedGreen?0x8000u:0)|
                                    (signs&gpu::ImageSignedRed?0x800000u:0)|(signs&gpu::ImageSignedAlpha?0x80000000u:0);
                for(size_t at=0;at+4<=scratch.size();at+=4){uint32_t texel;std::memcpy(&texel,&scratch[at],4);texel^=flip;std::memcpy(&scratch[at],&texel,4);}
            }
            rows=temp_recomp::PackedImageRows(scratch,pitch,std::max(d.depth>>level,1u));}
        return true;
    }
};
} // namespace xdk
