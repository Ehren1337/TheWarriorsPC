#pragma once
#include "xdk/projection_state.h"
#include "xdk/adjusted_projection.h"
#include <stdexcept>
#include <cstring>
#include <utility>

namespace xdk {
struct ProjectionDeviceLayout {
    uint32_t device=0,bytes=0,transforms=0,flags=0,near_depth=0,far_depth=0,inverse_far=0,adjusted=0;
    uint32_t viewport=0,super_x=0,super_y=0,z_scale=0,dirty=0,z_enable=0;
    std::array<uint32_t,10> transform_dirty{};
};
inline void RequireProjectionLayout(const ProjectionDeviceLayout&l){
    auto span=[&](uint32_t offset,uint32_t size){return !(offset&3)&&offset<l.bytes&&size<=l.bytes-offset;};
    if(!l.device||l.bytes<64||uint64_t(l.device)+l.bytes>uint64_t(UINT32_MAX)+1||
       !span(l.transforms,640)||!span(l.adjusted,64)||!span(l.viewport,24)||
       !span(l.flags,4)||!span(l.near_depth,4)||!span(l.far_depth,4)||!span(l.inverse_far,4)||
       !span(l.super_x,4)||!span(l.super_y,4)||!span(l.z_scale,4)||
       !l.dirty||!l.z_enable||(l.dirty&3)||(l.z_enable&3)||l.dirty==l.z_enable)
        throw std::invalid_argument("Unsupported native projection CPU layout");
    const std::array<std::pair<uint32_t,uint32_t>,10>fields={{{l.transforms,640},{l.adjusted,64},{l.viewport,24},
        {l.flags,4},{l.near_depth,4},{l.far_depth,4},{l.inverse_far,4},{l.super_x,4},{l.super_y,4},{l.z_scale,4}}};
    for(unsigned i=0;i<fields.size();++i)for(unsigned j=0;j<i;++j)
        if(fields[i].first<fields[j].first+fields[j].second&&fields[j].first<fields[i].first+fields[i].second)
            throw std::invalid_argument("Overlapping native projection layout fields");
    for(auto global:{l.dirty,l.z_enable})if(uint64_t(global)<uint64_t(l.device)+l.bytes&&uint64_t(global)+4>l.device)
        throw std::invalid_argument("Projection global overlaps CPU device");
    for(auto mask:l.transform_dirty)if(!mask)throw std::invalid_argument("Unknown native transform dirty mask");
}
// Pass canonical host spans,so two virtual addresses of the same allocation
// have the same overlap behavior. The overlap case preserves forward MOVSD
// propagation;memmove would produce a different matrix when destination>source.
inline void CopyProjectionMatrixForward(void*destination,const void*source){
    auto*to=static_cast<uint8_t*>(destination);auto*from=static_cast<const uint8_t*>(source);
    const auto d=reinterpret_cast<uintptr_t>(to),s=reinterpret_cast<uintptr_t>(from);
    if(d==s)return;
    if((d>s?d-s:s-d)>=64){std::memcpy(to,from,64);return;}
    for(unsigned n=0;n<16;++n){uint32_t word;std::memcpy(&word,from+n*4,4);std::memcpy(to+n*4,&word,4);}
}
template<class Memory>
inline void UpdateAdjustedDeviceProjection(const ProjectionDeviceLayout&l,Memory&m,uint16_t precision){
    RequireProjectionLayout(l);
    AdjustedProjectionInputs in;
    in.width=m.Read(l.device+l.viewport+8);in.height=m.Read(l.device+l.viewport+12);
    in.super_x=m.Read(l.device+l.super_x);in.super_y=m.Read(l.device+l.super_y);
    in.min_z=m.Read(l.device+l.viewport+16);in.max_z=m.Read(l.device+l.viewport+20);
    in.z_scale=m.Read(l.device+l.z_scale);in.inverse_far=m.Read(l.device+l.inverse_far);
    in.z_enable=m.Read(l.z_enable);in.precision=precision;
    std::array<uint32_t,16>projection;
    for(unsigned n=0;n<16;++n)projection[n]=m.Read(l.device+l.transforms+64+n*4);
    const auto planned=PlanAdjustedProjection(in,projection);
    for(unsigned n=0;n<16;++n)m.Write(l.device+l.adjusted+n*4,planned.matrix[n]);
    m.Write(l.dirty,m.Read(l.dirty)|0x200);
}
// Memory supplies native mapped reads/writes and an exact forward 16-word copy.
// The same semantic path handles aliases;there is no source-function fallback.
template<class Memory>
inline bool UpdateDeviceTransform(const ProjectionDeviceLayout&l,Memory&m,uint32_t type,
                                  uint32_t matrix,uint16_t precision){
    if(type>=10)return false;
    RequireProjectionLayout(l);
    if(!matrix||matrix>UINT32_MAX-63)throw std::invalid_argument("Invalid native projection matrix span");
    const uint32_t destination=l.device+l.transforms+type*64;
    m.CopyForward64(destination,matrix);
    m.PublishMatrix(type,destination);
    m.Write(l.dirty,m.Read(l.dirty)|l.transform_dirty[type]);
    if(type==1){
        auto field=[&](ProjectionField f){
            switch(f){case ProjectionField::Near:return l.device+l.near_depth;
                case ProjectionField::Far:return l.device+l.far_depth;
                case ProjectionField::InverseFar:return l.device+l.inverse_far;
                case ProjectionField::Flags:return l.device+l.flags;}
            __builtin_unreachable();
        };
        UpdateProjectionState([&](unsigned n){return m.Read(matrix+n*4);},
            [&](ProjectionField f){return m.Read(field(f));},
            [&](ProjectionField f,uint32_t value){m.Write(field(f),value);},precision);
        UpdateAdjustedDeviceProjection(l,m,precision);
        m.NotifyFixedSystem();
    }
    return true;
}
} // namespace xdk
