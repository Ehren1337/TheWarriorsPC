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
// Carried forward from the projectâ€™s bundled runtime/gpu/copy.h.
#pragma once
#include <cstdint>
#include <cstring>
#include <span>
namespace gpu {
enum class SurfaceMemoryOrder:uint8_t {Linear,Morton};
struct SurfaceMemoryLayout {
    uint32_t width=0,height=0,pitch=0,compatibility=0;
    uint8_t unit_bytes=4,block_width=1,block_height=1;
    SurfaceMemoryOrder order=SurfaceMemoryOrder::Linear;
};
struct Surface;
struct CopyRect {int32_t left,top,right,bottom;};
struct CopyPoint {int32_t x,y;};
// Whole-copy destination policy and incompatible CPU-layout handling are explicit.
enum CopyBehavior:uint32_t {CopyGpuWholeAtOrigin=1,CopyIgnoreIncompatible=2,CopyCpuWholeFirstPoint=4};
struct CopyRegions {std::span<const CopyRect>rects;std::span<const CopyPoint>points;uint32_t behavior=0;};
inline bool ValidCopyRegions(CopyRegions r){
    if((!r.rects.empty()&&!r.rects.data())||(!r.points.empty()&&!r.points.data()))return false;
    if(r.rects.size()>UINT32_MAX/sizeof(CopyRect)||r.points.size()>UINT32_MAX/sizeof(CopyPoint))return false;
    if(r.behavior&~uint32_t(7))return false;
    return r.rects.empty()||r.points.empty()||r.points.size()==r.rects.size();
}
// Copy metadata keeps signed32-bit coordinates. GPU controllers and CPU storage
// apply their own clipping; no legacy pointer list is needed.
inline bool ValidHostCopyRegions(CopyRegions r){
    return ValidCopyRegions(r)&&!(reinterpret_cast<uintptr_t>(r.rects.data())%alignof(CopyRect))&&!(reinterpret_cast<uintptr_t>(r.points.data())%alignof(CopyPoint));
}
// Optional CPU storage boundary. CanCopy may run on producer and consumer
// threads: synchronize mutable registries. Copy executes in render order and
// must publish destination write epochs before returning success, even for an
// accepted clipped-empty copy. Keep storage alive through CPU consumption.
class SurfaceCopySource {
public:
    virtual ~SurfaceCopySource()=default;
    virtual bool CanCopy(const Surface&,const Surface&)const=0;
    virtual bool Copy(const Surface&,const Surface&,CopyRegions)=0;
};
inline bool UseNativeSurfaceCopies(const char*value){return !value||!std::strcmp(value,"1");}
} // namespace gpu
