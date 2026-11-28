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
// Carried forward from runtime/xdk/viewport_publication.h.
#pragma once
#include "projection_state.h"
#include "../../runtime/cpu/exact_scalar_sse.h"
#include <array>
#include <bit>
#include <cstdint>

namespace xdk {
struct ViewportPublicationInputs {
    std::array<uint32_t,6> viewport{};
    std::array<uint32_t,2> offset{},program_bounds{},fixed_bounds{};
    uint32_t super_x=0,super_y=0,z_scale=0,near_depth=0,inverse_far=0;
    uint32_t shader_flags=0,device_flags=0,bound_control=0,z_enable=0,multisample=0;
    uint16_t precision=0x300;
};
struct ViewportVectors { std::array<uint32_t,4>offset{},scale{}; };
struct ViewportPublication {
    ViewportVectors vectors;
    std::array<uint32_t,2>bounds{},program_bounds{},fixed_bounds{};
    bool offset=false,scale=false,program_bounds_written=false,fixed_bounds_written=false;
};
namespace viewport_publication_detail {
using projection_state_detail::Add;
using projection_state_detail::Subtract;
using projection_state_detail::Multiply;
inline double Load(uint32_t bits){const float value=std::bit_cast<float>(bits);double out;__asm__ volatile("cvtss2sd %1,%0":"=x"(out):"xm"(value));return out;}
inline uint32_t Store(double value){return std::bit_cast<uint32_t>(float(value));}
inline uint32_t MultiplyStored(uint32_t a,uint32_t b){return std::bit_cast<uint32_t>(x86_sse_mul_scalar(std::bit_cast<float>(a),std::bit_cast<float>(b)));}
inline double Round(double value,uint16_t precision){if(precision&0x300)return value;volatile float v=float(value);return double(v);}
inline double Extent(uint32_t word,uint16_t precision){const auto v=int32_t(word);return v<0?Round(Add(double(v),4294967296.0),precision):double(v);}
inline std::array<double,2> Origin(const ViewportPublicationInputs&in){
    auto x=Round(Multiply(Extent(in.viewport[0],in.precision),Load(in.super_x)),in.precision);
    x=Round(Add(Load(in.offset[0]),x),in.precision);
    auto y=Round(Multiply(Extent(in.viewport[1],in.precision),Load(in.super_y)),in.precision);
    y=Round(Add(Load(in.offset[1]),y),in.precision);
    if((in.device_flags&0x8000)&&in.multisample){x=Round(Subtract(x,.5),in.precision);y=Round(Subtract(y,.5),in.precision);}
    return {x,y};
}
inline std::array<uint32_t,2> PublishBounds(const std::array<uint32_t,2>&cache){
    // The qualified source runtime retains the lower raw word while its FP
    // load remains observable;the upper word is narrowed from the live stack.
    const auto upper=Store(Load(cache[1]));(void)Load(cache[0]);return {cache[0],upper};
}
}
// The original math routine is a separate call. Retain that boundary while
// computing semantic viewport vectors,without emitting source GPU packets.
__attribute__((noinline)) inline ViewportVectors PlanViewportVectors(const ViewportPublicationInputs&in){
    using namespace viewport_publication_detail;
    const auto origin=Origin(in);
    auto hw=Round(Multiply(Extent(in.viewport[2],in.precision),Load(in.super_x)),in.precision);
    const auto hw_bits=Store(Multiply(hw,.5));
    auto hh=Round(Multiply(Extent(in.viewport[3],in.precision),Load(in.super_y)),in.precision);
    const auto hh_bits=Store(Multiply(hh,-.5));
    const auto range=Round(Subtract(Load(in.viewport[5]),Load(in.viewport[4])),in.precision);
    const auto range_bits=Store(Multiply(Load(in.z_scale),range));
    const auto offset_bits=MultiplyStored(in.viewport[4],in.z_scale);
    ViewportVectors out;
    out.offset={Store(Add(Load(hw_bits),origin[0])),Store(Round(Subtract(origin[1],Load(hh_bits)),in.precision)),offset_bits,0};
    out.scale={hw_bits,hh_bits,range_bits,0};
    return out;
}
__attribute__((noinline)) inline ViewportPublication PlanViewportPublication(const ViewportPublicationInputs&in){
    using namespace viewport_publication_detail;
    ViewportPublication out;out.program_bounds=in.program_bounds;out.fixed_bounds=in.fixed_bounds;
    if(in.shader_flags&0x12){
        out.vectors=PlanViewportVectors(in);out.offset=out.scale=!(in.device_flags&0x200);
        if(!(in.bound_control&2)){
            out.program_bounds[1]=in.z_scale;
            if(in.z_enable==2){const auto scaled_near=Round(Multiply(Load(in.near_depth),Load(in.inverse_far)),in.precision);
                out.program_bounds[0]=Store(Multiply(scaled_near,Load(in.z_scale)));}
            else out.program_bounds[0]=0;
            out.program_bounds_written=true;
        }
        out.bounds=PublishBounds(out.program_bounds);
    }else{
        const auto origin=Origin(in);out.vectors.offset={Store(origin[0]),Store(origin[1]),0,0};out.offset=true;
        if(!(in.bound_control&1)){
            if(in.z_enable==2){const auto scaled_near=Round(Multiply(Load(in.near_depth),Load(in.inverse_far)),in.precision);
                out.fixed_bounds[1]=in.z_scale;out.fixed_bounds[0]=Store(Round(Multiply(Load(in.z_scale),scaled_near),in.precision));}
            else{out.fixed_bounds[0]=MultiplyStored(in.z_scale,in.viewport[4]);
                out.fixed_bounds[1]=Store(Round(Multiply(Load(in.viewport[5]),Load(in.z_scale)),in.precision));}
            out.fixed_bounds_written=true;
        }
        out.bounds=PublishBounds(out.fixed_bounds);
    }
    return out;
}
}
