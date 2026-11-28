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
// Carried forward from the projectâ€™s bundled runtime/gpu/surface_storage.h.
// Captured native surface pixels/storage; no source resource header.
#pragma once
#include "native_image.h"
#include "native_surface_copy_types.h"
#include "native_surface.h"
#include "native_surface_memory.h"
#include <algorithm>
#include <stdexcept>
namespace gpu {
struct SurfaceStorage {
    ImageView image;
    uint8_t* mirror_data=nullptr;
    SurfaceMemoryLayout layout;
    uint32_t copy_bytes=0,mirror_bytes=0;
    // Set only when layout.pitch also describes the target CPU mirror.
    uint8_t writable=0,raw_only=0,explicit_mirror_pitch=0;
    uint8_t mirror_alignment_log2:5=6;
    SurfaceDepthFormat depth_format:3=SurfaceDepthFormat::Fixed;
};
inline bool SurfaceStorageBound(const SurfaceStorage&s){return ImageBound(s.image);}
inline bool HasPackedColorMirror(const SurfaceStorage& storage) noexcept {
    return storage.copy_bytes != 0 && storage.image.description.format == ImageFormat::Bgra8 &&
           !storage.image.description.shadow && storage.layout.unit_bytes == 2 &&
           storage.layout.block_width == 1 && storage.layout.block_height == 1;
}

inline bool SurfaceMirrorBound(const SurfaceStorage&s){return s.mirror_data||s.mirror_bytes||s.explicit_mirror_pitch;}
inline SurfaceCpuBacking CaptureSurfaceCpuBacking(const SurfaceStorage&s,uint32_t width,uint32_t height,bool depth){
    if(!SurfaceMirrorBound(s))return {};
    if(!s.mirror_data||!s.mirror_bytes||s.mirror_alignment_log2>16||s.explicit_mirror_pitch>1||!width||!height)throw std::invalid_argument("Invalid captured surface CPU backing");
    // A packed Xbox color surface retains its original encoding. A zero
    // pitch denotes encoded bytes for change detection. Only BGRA rows have a pitch here.
    if (!depth && HasPackedColorMirror(s)) {
        const uint64_t row = uint64_t(width) * s.layout.unit_bytes;
        const uint64_t pitch = s.layout.order == SurfaceMemoryOrder::Linear ? s.layout.pitch : row;
        if (s.explicit_mirror_pitch || s.layout.width != width || s.layout.height != height ||
            s.layout.order > SurfaceMemoryOrder::Morton || pitch < row || pitch > UINT32_MAX ||
            pitch * height != s.copy_bytes ||
            s.copy_bytes > s.mirror_bytes || s.copy_bytes > s.image.bytes.size())
            throw std::invalid_argument("Invalid packed color CPU backing");
        return {s.mirror_data, s.copy_bytes, 0};
    }
    const uint64_t row=uint64_t(width)*4,alignment=depth?1:uint64_t(1)<<s.mirror_alignment_log2;
    const uint64_t pitch=s.explicit_mirror_pitch?s.layout.pitch:(row+alignment-1)&~(alignment-1),bytes=pitch*height;
    if(pitch<row||pitch>UINT32_MAX||(height-1)*pitch+row>s.mirror_bytes)throw std::invalid_argument("Captured surface CPU backing is too short");
    return {s.mirror_data,uint32_t(std::min<uint64_t>(bytes,s.mirror_bytes)),uint32_t(pitch)};
}
inline bool ValidSurfaceStorage(const SurfaceStorage&s){
    if(s.depth_format>SurfaceDepthFormat::F24Stencil8||s.writable>1||s.raw_only>1||s.copy_bytes>s.image.bytes.size()||s.mirror_alignment_log2>16||bool(s.mirror_data)!=bool(s.mirror_bytes)||(s.explicit_mirror_pitch&&(!s.mirror_data||!s.layout.pitch||s.explicit_mirror_pitch>1)))return false;
    if(!SurfaceStorageBound(s))return !s.writable&&!s.raw_only&&!s.copy_bytes;
    if(s.raw_only)return s.image.description.format==ImageFormat::Unknown;
    return ValidImage(s.image);
}
} // namespace gpu
