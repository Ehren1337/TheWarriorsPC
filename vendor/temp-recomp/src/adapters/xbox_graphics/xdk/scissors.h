#pragma once
#include "xdk/viewport_request.h"
#include "xdk/inline_window_clip.h"

namespace xdk {
struct ScissorDeviceLayout {
    uint32_t device=0,bytes=0,rectangles=0,count=0,exclusive=0;
    uint32_t viewport=0,super_x=0,super_y=0,full_width=0,full_height=0;
};
inline void RequireScissorLayout(const ScissorDeviceLayout&l){
    if(!l.device||l.bytes<128||l.device>UINT32_MAX-l.bytes)throw std::invalid_argument("Unknown native scissor device");
    const std::array<std::pair<uint32_t,uint32_t>,9>fields={{{l.rectangles,128},{l.count,4},{l.exclusive,4},{l.viewport,24},
        {l.super_x,4},{l.super_y,4},{l.full_width,4},{l.full_height,4},{0,4}}};
    for(unsigned i=0;i<fields.size();++i){auto[a,n]=fields[i];if((a&3)||a>=l.bytes||n>l.bytes-a)throw std::invalid_argument("Unknown native scissor field");
        for(unsigned j=0;j<i;++j){auto[b,m]=fields[j];if(a<b+m&&b<a+n)throw std::invalid_argument("Overlapping native scissor fields");}}
}
inline uint32_t SignedScissorCoordinate(uint32_t word,uint32_t scale,uint16_t precision,bool stored_product=false){
    using namespace viewport_publication_detail;
    auto scaled=Round(Multiply(double(std::bit_cast<int32_t>(word)),Load(scale)),precision);
    if(stored_product)scaled=Load(Store(scaled));
    return ConvertViewportCoordinate(Store(Add(scaled,.5)));
}
template<class Memory>
inline void UpdateDeviceScissors(const ScissorDeviceLayout&l,Memory&m,uint32_t count,uint32_t exclusive,uint32_t source,uint16_t precision){
    RequireScissorLayout(l);
    if(count>8|| (count&&(!source||source>UINT32_MAX-(count*16-1))))throw std::invalid_argument("Invalid native scissor request");
    const uint32_t sx=m.Read(l.device+l.super_x),sy=m.Read(l.device+l.super_y);
    ScissorPublication p;p.count=count;p.exclusive=exclusive;p.single_window=!count||(count==1&&!exclusive);
    if(!count){for(unsigned n=0;n<4;++n)p.window[n]=RoundedViewportCoordinate(m.Read(l.device+l.viewport+n*4),n%2?sy:sx,precision);}
    else if(p.single_window){
        for(unsigned n=0;n<4;++n)p.logical[n]=m.Read(source+n*4);
        const auto left=SignedScissorCoordinate(p.logical[0],sx,precision),top=SignedScissorCoordinate(p.logical[1],sy,precision);
        const auto right=SignedScissorCoordinate(p.logical[2],sx,precision),bottom=SignedScissorCoordinate(p.logical[3],sy,precision);
        p.window={left,top,right-left,bottom-top};
    }else{
        p.window={0,0,m.Read(l.device+l.full_width),m.Read(l.device+l.full_height)};
        for(unsigned i=0;i<count;++i){
            // Source computes right before reloading its stored left product,
            // then bottom before top. Preserve that observable FP order.
            for(unsigned n=0;n<4;++n)p.logical[i*4+n]=m.Read(source+i*16+n*4);
            using namespace viewport_publication_detail;
            const auto left_product=Store(Round(Multiply(double(std::bit_cast<int32_t>(p.logical[i*4])),Load(sx)),precision));
            const auto right=SignedScissorCoordinate(p.logical[i*4+2],sx,precision);
            const auto left=ConvertViewportCoordinate(Store(Add(Load(left_product),.5)));
            const auto top_product=Store(Round(Multiply(double(std::bit_cast<int32_t>(p.logical[i*4+1])),Load(sy)),precision));
            const auto bottom=SignedScissorCoordinate(p.logical[i*4+3],sy,precision);
            const auto top=ConvertViewportCoordinate(Store(Add(Load(top_product),.5)));
            p.bounds[i]={left,top,right,bottom};
        }
    }
    // Original library retains the caller's raw rectangle words after preparing
    // GPU work. Forward word copies preserve aliases into its CPU rectangle bank.
    for(unsigned n=0;n<count*4;++n)m.Write(l.device+l.rectangles+n*4,m.Read(source+n*4));
    m.Write(l.device+l.count,count);m.Write(l.device+l.exclusive,exclusive);
    m.PublishScissors(p);
}
}
