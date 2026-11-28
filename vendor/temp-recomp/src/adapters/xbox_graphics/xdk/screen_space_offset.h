#pragma once
#include "xdk/viewport_publication.h"
#include <stdexcept>
namespace xdk {
inline uint32_t ScreenSpaceOffsetBits(uint32_t input,uint32_t bias,uint16_t precision=0x300){
    if((bias&0x7f800000)==0x7f800000)throw std::invalid_argument("Native screen offset requires a finite library bias");
    using namespace viewport_publication_detail;
    return Store(Round(Add(Load(input),Load(bias)),precision));
}
struct ScreenOffsetLayout { uint32_t device=0,bytes=0,offset=0,bias=0; };
inline void RequireScreenOffsetLayout(const ScreenOffsetLayout&l){
    if(!l.device||l.device>UINT32_MAX-l.bytes||!l.bytes||(l.offset&3)||l.offset>=l.bytes||l.bytes-l.offset<8||
       !l.bias||(l.bias&3)||l.bias>UINT32_MAX-3)
        throw std::invalid_argument("Unknown native screen-offset layout");
    if(l.bias<l.device+l.bytes&&l.device<l.bias+4)
        throw std::invalid_argument("Native screen-offset library bias overlaps device state");
}
template<class Memory>
inline void UpdateDeviceScreenOffset(const ScreenOffsetLayout&l,Memory&m,uint32_t x,uint32_t y,uint16_t precision){
    RequireScreenOffsetLayout(l);
    const auto bias=m.Read(l.bias);
    if((bias&0x7f800000)==0x7f800000)throw std::invalid_argument("Native screen offset requires a finite library bias");
    m.Write(l.device+l.offset,ScreenSpaceOffsetBits(x,bias,precision));
    m.Write(l.device+l.offset+4,ScreenSpaceOffsetBits(y,m.Read(l.bias),precision));
    m.PublishScreenOffsetBank(x,y);m.NotifyFixedSystem();
}
}
