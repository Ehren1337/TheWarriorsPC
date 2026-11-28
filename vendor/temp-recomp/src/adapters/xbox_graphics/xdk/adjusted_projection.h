#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <span>
#include <immintrin.h>

namespace xdk {
namespace adjusted_projection_detail {
#if !defined(__SSE__) || !(defined(__clang__) || defined(__GNUC__))
#error Ordered native matrix math requires the supported Clang/GNU x86 SSE backend.
#endif
// Intrinsics may commute operands and select a different NaN payload. Preserve
// the library's vector operand order and host rounding/status explicitly.
inline __m128 Multiply(__m128 a,__m128 b){__asm__ volatile("mulps %1,%0":"+x"(a):"xm"(b));return a;}
inline __m128 Add(__m128 a,__m128 b){__asm__ volatile("addps %1,%0":"+x"(a):"xm"(b));return a;}
}
struct AdjustedProjectionInputs {
    uint32_t width=0,height=0,super_x=0,super_y=0,min_z=0,max_z=0;
    uint32_t z_scale=0,inverse_far=0,z_enable=0;
    uint16_t precision=0x300;
};
struct AdjustedProjection {
    std::array<uint32_t,16> viewport{},matrix{};
};
// Keep the scalar planning boundary stable,as in the qualified source producer.
// Explicit native scalar/SIMD matrix operations. Source-library CPU mirrors
// consume these bits;native rendering still consumes named matrices directly.
__attribute__((noinline)) inline AdjustedProjection PlanAdjustedProjection(const AdjustedProjectionInputs&in,
                                                 std::span<const uint32_t,16>projection){
    auto load=[](uint32_t v){return double(std::bit_cast<float>(v));};
    auto store=[](double v){return std::bit_cast<uint32_t>(float(v));};
    auto round=[&](double v){if(in.precision&0x300)return v;volatile float narrowed=float(v);return double(narrowed);};
    auto extent=[&](uint32_t v){double x=double(int32_t(v));return int32_t(v)<0?round(x+4294967296.0):x;};
    double hw=round(extent(in.width)*load(in.super_x));hw=round(hw*.5);
    const auto hw_bits=store(hw);
    double hh=round(extent(in.height)*load(in.super_y));hh=round(hh*-.5);
    const auto hh_bits=store(hh),negative_hh=store(-hh);
    double range=round(load(in.max_z)-load(in.min_z));range=range*load(in.z_scale);
    const auto range_bits=store(range);
    const auto offset_bits=store(load(in.z_scale)*load(in.min_z));
    AdjustedProjection out;
    if(in.z_enable==2){
        const double depth=round(load(in.inverse_far)*load(in.z_scale));
        // These two results remain live in the source FP stack while later
        // terms are computed,so retain their intermediate precision round.
        out.viewport[0]=store(round(hw*depth));
        out.viewport[5]=store(round(load(hh_bits)*depth));
        out.viewport[10]=store(round(depth*load(range_bits)));
        out.viewport[12]=store(round(depth*load(hw_bits)));
        out.viewport[13]=store(round(depth*load(negative_hh)));
        out.viewport[14]=store(round(depth*load(offset_bits)));
        out.viewport[15]=store(depth);
    }else{
        out.viewport[0]=store(hw);out.viewport[5]=hh_bits;
        out.viewport[10]=range_bits;out.viewport[12]=hw_bits;
        out.viewport[13]=negative_hh;out.viewport[14]=offset_bits;
        out.viewport[15]=0x3f800000;
    }
    __m128 rows[4];
    for(unsigned row=0;row<4;++row)std::memcpy(&rows[row],out.viewport.data()+row*4,16);
    for(unsigned row=0;row<4;++row){
        const auto* x=projection.data()+row*4;
        auto a=adjusted_projection_detail::Multiply(_mm_set1_ps(std::bit_cast<float>(x[0])),rows[0]);
        const auto b=adjusted_projection_detail::Multiply(_mm_set1_ps(std::bit_cast<float>(x[1])),rows[1]);
        const auto c=adjusted_projection_detail::Multiply(_mm_set1_ps(std::bit_cast<float>(x[2])),rows[2]);
        const auto d=adjusted_projection_detail::Multiply(_mm_set1_ps(std::bit_cast<float>(x[3])),rows[3]);
        a=adjusted_projection_detail::Add(a,b);a=adjusted_projection_detail::Add(a,c);a=adjusted_projection_detail::Add(a,d);
        std::memcpy(out.matrix.data()+row*4,&a,16);
    }
    return out;
}
} // namespace xdk
