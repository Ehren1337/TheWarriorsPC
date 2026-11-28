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
// Carried forward from runtime/xdk/framebuffer.h.
#pragma once
#include "../../render/xbox_texture_types.h"
#include <stdexcept>
#include <atomic>
namespace xdk {
// Native callback delivery can read one coherent CreateDevice layout without
// acquiring the producer's graphics lock or borrowing mutable frontend state.
class FramebufferMode {
    std::atomic<uint64_t>value_{0};
public:
    struct Snapshot{uint32_t width,height,format;};
    bool Publish(uint32_t width,uint32_t height,uint32_t format){
        const bool valid=width&&height&&width<=65535&&height<=65535;
        value_.store(valid?(uint64_t(format)<<32)|(uint64_t(height)<<16)|width:0,std::memory_order_release);
        return valid;
    }
    Snapshot Read()const{
        const auto value=value_.load(std::memory_order_acquire);
        if(!value)throw std::invalid_argument("Native framebuffer mode is unavailable");
        return {uint32_t(value&65535),uint32_t((value>>16)&65535),uint32_t(value>>32)};
    }
};

// Display layout comes from the native CreateDevice contract. The register
// changes only scanout identity; it does not rotate or edit CPU surface records.
template<class Backing>
gpu::TextureDesc DescribeFramebuffer(uint32_t offset,uint32_t width,uint32_t height,
    uint32_t format,uint32_t physical_bytes,uint32_t kernel_bytes,Backing&&backing){
 const uint64_t pitch=(uint64_t(width)*4+63)&~uint64_t(63),extent=pitch*height;
 if((format!=0x12&&format!=0x1e)||!width||!height||width>=16384||height>=16384||
    offset<kernel_bytes||(offset&63)||!extent||extent>physical_bytes||
    uint64_t(offset)+extent>physical_bytes||!backing(offset,uint32_t(extent)))
    throw std::invalid_argument("Unsupported native framebuffer layout/backing");
 gpu::TextureDesc d;d.data=offset;d.width=width;d.height=height;
 d.format=format;d.pitch=uint32_t(pitch);d.linear=true;return d;
}
} // namespace xdk
