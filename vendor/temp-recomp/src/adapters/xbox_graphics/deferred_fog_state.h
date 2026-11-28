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
// Carried forward from runtime/xdk/deferred_fog_state.h.
#pragma once
#include "viewport_publication.h"
#include <array>
#include <cstdint>
#include <cmath>
#include <utility>

namespace xdk {
// Complete semantic output of the supported SDK's deferred fog producer.
// Inputs are observable CPU records,not a title address or GPU packet stream.
enum class FogCurve5849:uint32_t { Linear,Exponential,ExponentialSquared };
enum class FogCoordinate5849:uint32_t { SpecularAlpha,RadialDistance,PlanarDepth };
struct DeferredFogInputs5849 {
    uint32_t enabled=0,table_mode=0,start=0,end=0,density=0,range=0;
    uint32_t specular=0,pixel_shader=0,final_inputs=0;
    uint32_t unit=0,linear_equal=0,exponential_scale=0,squared_scale=0;
    uint16_t precision=0x300;
};
struct DeferredFogPlan5849 {
    bool enabled=false,parameters_written=false,final_written=false;
    FogCurve5849 curve=FogCurve5849::Linear;
    FogCoordinate5849 coordinate=FogCoordinate5849::SpecularAlpha;
    std::array<uint32_t,3>parameters{};
    // The final combiner uses the current diffuse result,optional specular,
    // optional fog interpolation,and the original diffuse alpha.
    bool final_fog=false,final_specular=false;
    bool comparison_written=false;
    uint16_t comparison=0;
};
namespace deferred_fog_detail {
inline uint32_t Narrow(double value){
    float out;__asm__ volatile("cvtsd2ss %1,%0":"=x"(out):"xm"(value));
    return std::bit_cast<uint32_t>(out);
}
inline double Precision(double value,uint16_t precision){
    return precision&0x300?value:viewport_publication_detail::Load(Narrow(value));
}
inline double Divide(double numerator,double denominator){
    __asm__ volatile("divsd %1,%0":"+x"(numerator):"xm"(denominator));return numerator;
}
inline double Negate(double value){
    // FCHS flips the sign without introducing a new arithmetic NaN choice.
    return std::bit_cast<double>(std::bit_cast<uint64_t>(value)^0x8000000000000000ull);
}
}
inline DeferredFogPlan5849 PlanDeferredFog5849(const DeferredFogInputs5849&in){
    using namespace viewport_publication_detail;
    using namespace deferred_fog_detail;
    DeferredFogPlan5849 out;
    out.enabled=in.enabled!=0;
    out.final_written=!in.pixel_shader||!in.final_inputs;
    out.final_fog=out.enabled;out.final_specular=in.specular!=0;
    if(!out.enabled)return out;
    out.parameters_written=true;
    out.coordinate=in.range?FogCoordinate5849::RadialDistance:FogCoordinate5849::PlanarDepth;
    if(!in.table_mode){
        out.coordinate=FogCoordinate5849::SpecularAlpha;
        out.parameters={0x3f800000u,0x3f800000u,0};
    }else if(in.table_mode==3){
        const double first=Load(in.start),last=Load(in.end);
        out.comparison_written=true;
        out.comparison=std::isnan(first)||std::isnan(last)?0x4500u:
                       last==first?0x4000u:last<first?0x100u:0u;
        // Equality alone takes the library's special coefficient. Unordered
        // comparisons continue through the ordinary division,as its TEST/JNP
        // sequence does. Retain intermediate precision and store order.
        double slope=first==last?Load(in.linear_equal):Precision(Divide(Load(in.unit),Precision(Subtract(last,first),in.precision)),in.precision);
        const auto product=Precision(Multiply(Load(in.end),slope),in.precision);
        out.parameters[0]=Narrow(Precision(Add(product,Load(in.unit)),in.precision));
        out.parameters[1]=Narrow(Negate(slope));
    }else{
        out.curve=in.table_mode==1?FogCurve5849::Exponential:FogCurve5849::ExponentialSquared;
        out.parameters[0]=0x3fc00000u;
        const uint32_t scale=in.table_mode==1?in.exponential_scale:in.squared_scale;
        out.parameters[1]=Narrow(Precision(Multiply(Load(in.density),Load(scale)),in.precision));
    }
    return out;
}

// No caller may substitute an enable-only update. The host first prepares
// native system-program ownership,then publishes that complete update before
// fog state and the conditional final-combiner change. Preparation failures
// precede all publication;there is no source cursor or temporary image buffer.
template<class Host>void PublishDeferredFog5849(const DeferredFogInputs5849&in,Host&host){
    auto system=host.PrepareFixedSystem();
    const auto plan=PlanDeferredFog5849(in);
    host.PublishFixedSystem(std::move(system));
    host.PublishFog(plan);
    if(plan.final_written)host.PublishFinal(plan.final_fog,plan.final_specular);
    if(plan.comparison_written)host.PublishComparison(plan.comparison);
}
} // namespace xdk
