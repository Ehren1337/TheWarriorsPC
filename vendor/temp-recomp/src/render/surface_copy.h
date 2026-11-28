#pragma once
#include "../runtime/host_write_exclusion.h"
#include "native_surface_copy_types.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <span>
namespace temp_recomp {
using CopyLayout=gpu::SurfaceMemoryOrder;
using CopyMemoryLayout=gpu::SurfaceMemoryLayout;
struct CopyReadView {CopyMemoryLayout layout;std::span<const uint8_t>bytes;};
struct CopyWriteView {CopyMemoryLayout layout;std::span<uint8_t>bytes;};
inline uint32_t CopyDeposit(uint32_t value,uint32_t mask){
    uint32_t result=0;for(uint32_t bit=1;mask;bit<<=1){uint32_t low=mask&(~mask+1);if(value&bit)result|=low;mask&=mask-1;}return result;
}
inline void CopyMortonMasks(uint32_t w,uint32_t h,uint32_t&mx,uint32_t&my){
    mx=my=0;uint32_t bit=1;unsigned wx=std::bit_width(w)-1,hy=std::bit_width(h)-1;
    for(unsigned i=0;i<std::max(wx,hy);++i){if(i<wx){mx|=bit;bit<<=1;}if(i<hy){my|=bit;bit<<=1;}}
}
inline uint64_t CopyMemoryExtent(const CopyMemoryLayout&d){
    if(!d.width||!d.height||d.width>32768||d.height>32768||!d.unit_bytes||d.unit_bytes>16||
       !((d.block_width==1&&d.block_height==1)||(d.block_width==4&&d.block_height==4)))return 0;
    const uint64_t w=(d.width+d.block_width-1)/d.block_width,h=(d.height+d.block_height-1)/d.block_height,row=w*d.unit_bytes;
    if(d.order==CopyLayout::Linear){if(d.pitch<row)return 0;return (h-1)*d.pitch+row;}
    if(d.order!=CopyLayout::Morton||d.block_width!=1||!std::has_single_bit(d.width)||!std::has_single_bit(d.height))return 0;
    uint32_t x,y;CopyMortonMasks(d.width,d.height,x,y);return (uint64_t(CopyDeposit(d.width-1,x)|CopyDeposit(d.height-1,y))+1)*d.unit_bytes;
}
inline bool CompatibleCopyLayouts(const CopyMemoryLayout&a,const CopyMemoryLayout&b){return a.unit_bytes==b.unit_bytes&&a.block_width==b.block_width&&a.block_height==b.block_height&&a.compatibility==b.compatibility;}
inline bool CopySpansOverlap(const void*a,size_t an,const void*b,size_t bn){
    if(!an||!bn)return false;auto x=reinterpret_cast<uintptr_t>(a),y=reinterpret_cast<uintptr_t>(b);return x>=y?x-y<bn:y-x<an;
}
inline bool CanCopySurfacePixels(CopyReadView a,CopyWriteView b){
    auto as=CopyMemoryExtent(a.layout),bs=CopyMemoryExtent(b.layout);
    return a.bytes.data()&&b.bytes.data()&&as&&bs&&as<=a.bytes.size()&&bs<=b.bytes.size()&&CompatibleCopyLayouts(a.layout,b.layout);
}
inline bool CopySurfacePixels(CopyReadView source,CopyWriteView destination,gpu::CopyRegions regions){
    if(!CanCopySurfacePixels(source,destination)||!gpu::ValidCopyRegions(regions)||
       CopySpansOverlap(destination.bytes.data(),destination.bytes.size(),regions.rects.data(),regions.rects.size_bytes())||
       CopySpansOverlap(destination.bytes.data(),destination.bytes.size(),regions.points.data(),regions.points.size_bytes()))return false;
    const auto write=HostWriteExclusion::AdmitNativeStore(
        destination.bytes.data(),destination.bytes.size());
    const auto&a=source.layout;const auto&b=destination.layout;uint32_t ax=0,ay=0,bx=0,by=0;
    if(a.order==CopyLayout::Morton)CopyMortonMasks(a.width,a.height,ax,ay);
    if(b.order==CopyLayout::Morton)CopyMortonMasks(b.width,b.height,bx,by);
    auto offset=[](const CopyMemoryLayout&d,uint32_t mx,uint32_t my,uint32_t x,uint32_t y){return d.order==CopyLayout::Linear?uint64_t(y)*d.pitch+uint64_t(x)*d.unit_bytes:uint64_t(CopyDeposit(x,mx)|CopyDeposit(y,my))*d.unit_bytes;};
    const int64_t ux=a.block_width,uy=a.block_height,aw=(a.width+ux-1)/ux,ah=(a.height+uy-1)/uy,bw=(b.width+ux-1)/ux,bh=(b.height+uy-1)/uy;
    const size_t n=regions.rects.empty()?((regions.behavior&gpu::CopyCpuWholeFirstPoint)?1:std::max<size_t>(1,regions.points.size())):regions.rects.size();std::array<uint8_t,16>cell;
    const bool overlap=CopySpansOverlap(source.bytes.data(),source.bytes.size(),destination.bytes.data(),destination.bytes.size());
    for(size_t i=0;i<n;++i){
        int64_t x0=0,y0=0,x1=a.width,y1=a.height,dx=0,dy=0;
        if(!regions.rects.empty()){const auto&r=regions.rects[i];x0=r.left;y0=r.top;x1=r.right;y1=r.bottom;dx=x0;dy=y0;}
        if(!regions.points.empty()){dx=regions.points[i].x;dy=regions.points[i].y;}
        x0/=ux;y0/=uy;dx/=ux;dy/=uy;x1=(x1+ux-1)/ux;y1=(y1+uy-1)/uy;
        // Preserve forward row/unit order, including self-overlap propagation.
        // Clip destination first to avoid iterating enormous offscreen regions.
        const int64_t left=std::max({x0,int64_t(0),x0-dx}),top=std::max({y0,int64_t(0),y0-dy});
        const int64_t right=std::min({x1,aw,x0-dx+bw}),bottom=std::min({y1,ah,y0-dy+bh});
        for(int64_t y=top;y<bottom;++y)for(int64_t x=left;x<right;++x){
            auto from=offset(a,ax,ay,uint32_t(x),uint32_t(y));auto to=offset(b,bx,by,uint32_t(dx+x-x0),uint32_t(dy+y-y0));
            const auto*input=source.bytes.data()+from;auto*output=destination.bytes.data()+to;
            if(!overlap||!CopySpansOverlap(input,a.unit_bytes,output,a.unit_bytes))std::memcpy(output,input,a.unit_bytes);
            else if(input!=output){std::memcpy(cell.data(),input,a.unit_bytes);std::memcpy(output,cell.data(),a.unit_bytes);}
        }
    }
    return true;
}
} // namespace temp_recomp
