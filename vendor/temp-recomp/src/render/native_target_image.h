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
// Carried forward from the project's bundled runtime/gpu/target_image.h.
// An explicit GPU-target dependency, never a borrowed CPU texture mirror.
#pragma once
#include "native_image.h"
#include <stdexcept>
namespace temp_recomp {
class TargetImageReader final:public gpu::ImageReader {
public:
    gpu::ImageSignature Signature(const gpu::ImageView&)const override{throw std::logic_error("Recorded GPU target is absent;CPU image fallback is unavailable");}
    bool Level(const gpu::ImageView&,uint32_t,uint32_t,const uint32_t*,bool,std::vector<uint8_t>&,ImageRows&,bool&)const override{
        throw std::logic_error("Recorded GPU target has no CPU image rows");
    }
};
inline const gpu::ImageReader* TargetImageSource(){static const TargetImageReader reader;return &reader;}
inline bool ValidTargetImageDescription(const gpu::ImageDescription&d){
    return d.width&&d.height&&d.width<16384&&d.height<16384&&d.depth==1&&d.levels&&d.levels<=15&&
        !(d.flags&~uint8_t(gpu::ImageRectCoordinates|gpu::ImageOpaqueAlpha))&&d.shadow<=gpu::kF24ShadowDepth&&
        (d.shadow!=gpu::kF24ShadowDepth||d.format==gpu::ImageFormat::R32Float)&&
        (d.format==gpu::ImageFormat::Bgra8||((d.format==gpu::ImageFormat::R32Float||d.format==gpu::ImageFormat::R16Unorm)&&d.shadow));
}
} // namespace temp_recomp
