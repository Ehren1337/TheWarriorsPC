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
// Carried forward from the projectâ€™s bundled runtime/gpu/surface.h.
#pragma once
#include <cstdint>
#include <cstring>
namespace gpu {
enum class SurfaceDepthFormat : uint8_t { Fixed, F16, F24Stencil8 };
// Native target identity is opaque. Dimensions describe the logical pixel area;
// rendering scale and widening remain backend policies. resource names the
// producer's ownership/fence token, never a pointer read by the renderer.
struct SurfaceDescription {
    uint32_t identity=0,width=0,height=0,resource=0;
    bool operator==(const SurfaceDescription&)const=default;
};
inline bool SurfaceDescribed(const SurfaceDescription&d){return d.identity||d.width||d.height||d.resource;}
inline bool ValidSurfaceDescription(const SurfaceDescription&d){
    // Size-key fields have14 bits. Reject unsupported extents before keying
    // instead of truncating dimensions or aliasing another target.
    return d.width && d.height && d.width<16384 && d.height<16384;
}
struct Surface;
class SurfaceSource {
public:
    virtual ~SurfaceSource()=default;
    // captured contains the recorder's immutable header snapshot. source keeps
    // the original ownership token and SetRenderTarget-time data identity.
    virtual SurfaceDescription Capture(const Surface&source,const Surface&captured)const=0;
    virtual bool CaptureRequired(const Surface&,Surface&)const {return false;}
};
// Experimental source conversion. Explicit native targets do not need this.
inline bool UseNativeSurfaceTargets(const char*value){return !value || !std::strcmp(value,"1");}
} // namespace gpu
