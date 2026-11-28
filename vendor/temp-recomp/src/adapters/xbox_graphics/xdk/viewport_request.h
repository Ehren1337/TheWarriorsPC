#pragma once
#include "xdk/projection_update.h"
#include "xdk/viewport_publication.h"
#include "cpu/x86_ops.h"
#include <algorithm>

namespace xdk {
struct ViewportRequestLayout {
    ProjectionDeviceLayout projection;
    uint32_t render_target=0,back_buffer=0,front_buffer=0,full_width=0,full_height=0;
    uint32_t resource_format=12,resource_size=16;
};
inline std::array<uint32_t,2> PixelContainerExtents(uint32_t format,uint32_t size){
    if(size)return {(size&0xfff)+1,((size>>12)&0xfff)+1};
    return {1u<<((format>>20)&15),1u<<((format>>24)&15)};
}
// Preserve the source runtime's separately compiled float-to-integer helper.
__attribute__((noinline)) inline uint32_t ConvertViewportCoordinate(uint32_t bits){
    return uint32_t(sse_cvtt(std::bit_cast<float>(bits)));
}
inline uint32_t RoundedViewportCoordinate(uint32_t value,uint32_t scale,uint16_t precision){
    using namespace viewport_publication_detail;
    const auto scaled=Round(Multiply(Extent(value,precision),Load(scale)),precision);
    return ConvertViewportCoordinate(Store(Add(scaled,.5)));
}
inline uint32_t LimitedViewportCoordinate(uint32_t value,uint32_t scale,uint32_t limit,uint16_t precision){
    using namespace viewport_publication_detail;
    if(RoundedViewportCoordinate(value,scale,precision)<=limit)return value;
    return ConvertViewportCoordinate(Store(projection_state_detail::Divide(Extent(limit,precision),Load(scale))));
}
inline void RequireViewportRequestLayout(const ViewportRequestLayout&l){
    RequireProjectionLayout(l.projection);const auto bytes=l.projection.bytes;
    const std::array offsets={l.render_target,l.back_buffer,l.front_buffer,l.full_width,l.full_height};
    for(auto offset:offsets)
        if((offset&3)||offset>=bytes||bytes-offset<4)throw std::invalid_argument("Unknown native viewport request field");
    for(unsigned i=0;i<offsets.size();++i)for(unsigned j=0;j<i;++j)
        if(offsets[i]==offsets[j])throw std::invalid_argument("Overlapping native viewport request fields");
    const auto&d=l.projection;
    const std::array<std::pair<uint32_t,uint32_t>,10>protected_fields={{{d.transforms,640},{d.adjusted,64},{d.viewport,24},
        {d.flags,4},{d.near_depth,4},{d.far_depth,4},{d.inverse_far,4},{d.super_x,4},{d.super_y,4},{d.z_scale,4}}};
    for(auto offset:offsets)for(auto [first,size]:protected_fields)
        if(offset<first+size&&first<offset+4)throw std::invalid_argument("Viewport request field overlaps CPU projection state");
    if(l.resource_format!=12||l.resource_size!=16)throw std::invalid_argument("Unsupported native pixel container layout");
}
// Reads endpoints before stores,but MinZ/MaxZ after the first four stores.
// This order preserves request aliases into the observable CPU viewport.
// Memory's reset/publication services publish native state;no GPU source calls.
template<class Memory,class RequestRead>
inline void UpdateDeviceViewportInputs(const ViewportRequestLayout&l,Memory&m,bool present,RequestRead read,uint16_t precision){
    RequireViewportRequestLayout(l);const auto&d=l.projection;const uint32_t viewport=d.device+d.viewport;
    if(present){
        uint32_t surface=m.Read(d.device+l.render_target);
        if(surface==m.Read(d.device+l.back_buffer))surface=m.Read(d.device+l.front_buffer);
        if(!surface||surface>UINT32_MAX-19)throw std::invalid_argument("Invalid native viewport surface span");
        const uint32_t size=m.Read(surface+l.resource_size);
        const auto dimensions=PixelContainerExtents(size?0:m.Read(surface+l.resource_format),size);
        const uint32_t x=read(0),y=read(1);
        const uint32_t end_x=std::min(x+read(2),dimensions[0]);
        const uint32_t end_y=std::min(y+read(3),dimensions[1]);
        const auto right=LimitedViewportCoordinate(end_x,m.Read(d.device+d.super_x),m.Read(d.device+l.full_width),precision);
        const auto bottom=LimitedViewportCoordinate(end_y,m.Read(d.device+d.super_y),m.Read(d.device+l.full_height),precision);
        m.Write(viewport,x);m.Write(viewport+12,bottom-y);m.Write(viewport+4,y);m.Write(viewport+8,right-x);
        m.Write(viewport+16,read(4));m.Write(viewport+20,read(5));
        m.Write(d.dirty,m.Read(d.dirty)|0x100);
    }
    m.PublishViewportBank(viewport);
    m.ResetScissors();
    UpdateAdjustedDeviceProjection(d,m,precision);
    m.PublishViewport();
}
template<class Memory>
inline void UpdateDeviceViewportRequest(const ViewportRequestLayout&l,Memory&m,uint32_t request,uint16_t precision){
    if(request>UINT32_MAX-23)throw std::invalid_argument("Invalid native viewport request span");
    UpdateDeviceViewportInputs(l,m,request!=0,[&](unsigned n){return m.Read(request+n*4);},precision);
}
// Immutable native requests avoid allocating a guest scratch record,for example
// when selecting a target's full viewport. Source-pointer requests keep aliases.
template<class Memory>
inline void UpdateDeviceViewportValues(const ViewportRequestLayout&l,Memory&m,std::span<const uint32_t,6>request,uint16_t precision){
    UpdateDeviceViewportInputs(l,m,true,[&](unsigned n){return request[n];},precision);
}
}
