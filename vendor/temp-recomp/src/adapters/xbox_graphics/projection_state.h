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
// Carried forward from runtime/xdk/projection_state.h.
#pragma once
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <span>

namespace xdk {
namespace projection_state_detail {
#if !defined(__SSE2__) || !(defined(__clang__) || defined(__GNUC__))
#error Ordered native projection math requires the supported Clang/GNU x86 SSE2 backend.
#endif
// C++ may commute NaN operands even without fast-math. Preserve the ordered
// scalar operations used by the qualified runtime's FP implementation.
inline double Add(double a,double b){__asm__ volatile("addsd %1,%0":"+x"(a):"xm"(b));return a;}
inline double Subtract(double a,double b){__asm__ volatile("subsd %1,%0":"+x"(a):"xm"(b));return a;}
inline double Multiply(double a,double b){__asm__ volatile("mulsd %1,%0":"+x"(a):"xm"(b));return a;}
inline double Divide(double a,double b){__asm__ volatile("divsd %1,%0":"+x"(a):"xm"(b));return a;}
}
enum class ProjectionField { Near,Far,InverseFar,Flags };
struct ProjectionState {
    uint32_t near_depth=0,far_depth=0x3f800000,inverse_far=0x3f800000,flags=0;
};
// Ordered semantic reads/writes keep source/device aliases observable without
// interpreting source instructions or maintaining a GPU command stream.
template<class MatrixRead,class FieldRead,class FieldWrite>
inline void UpdateProjectionState(MatrixRead&&matrix,FieldRead&&read,
                                  FieldWrite&&write,uint16_t precision){
    auto load=[](uint32_t bits){return double(std::bit_cast<float>(bits));};
    auto store=[](double value){return std::bit_cast<uint32_t>(float(value));};
    auto round=[&](double value){if(precision&0x300)return value;volatile float narrowed=float(value);return double(narrowed);};
    auto compare=[](double a,double b){
        if(std::isnan(a)||std::isnan(b))return uint16_t(0x4500);
        if(a>b)return uint16_t(0);
        if(a<b)return uint16_t(0x0100);
        return uint16_t(0x4000);
    };
    if(compare(load(matrix(10)),load(matrix(11)))!=0x4000&&compare(load(matrix(10)),0.0)!=0x4000){
        double near_value=round(projection_state_detail::Divide(load(matrix(14)),load(matrix(10))));
        near_value=round(projection_state_detail::Multiply(near_value,load(matrix(11))));
        write(ProjectionField::Near,store(projection_state_detail::Subtract(load(matrix(15)),near_value)));
        double far_value=round(projection_state_detail::Subtract(load(matrix(15)),load(matrix(14))));
        const double divisor=round(projection_state_detail::Subtract(load(matrix(10)),load(matrix(11))));
        far_value=round(projection_state_detail::Divide(far_value,divisor));
        far_value=round(projection_state_detail::Multiply(far_value,load(matrix(11))));
        // Far remains live through the precision round before its CPU store.
        // Near and inverse instead have final narrowing stores only in the
        // qualified compiled producer;an extra reload would flush subnormals.
        write(ProjectionField::Far,store(round(projection_state_detail::Add(far_value,load(matrix(15))))));
    }else{
        write(ProjectionField::Near,0);write(ProjectionField::Far,0x3f800000);
    }
    const double inverse=projection_state_detail::Divide(1.0,load(read(ProjectionField::Far)));
    const uint32_t flags=read(ProjectionField::Flags)&~2u;
    write(ProjectionField::Flags,flags);
    write(ProjectionField::InverseFar,store(inverse));
    if(compare(load(matrix(3)),0.0)==0x4000&&compare(load(matrix(7)),0.0)==0x4000&&
       compare(load(matrix(11)),0.0)==0x4000&&matrix(15)==0x3f800000)
        write(ProjectionField::Flags,flags|2);
}
inline ProjectionState PlanProjectionState(std::span<const uint32_t,16>matrix,
                                           uint32_t flags,uint16_t precision){
    ProjectionState out;out.flags=flags;
    auto field=[&](ProjectionField f)->uint32_t&{
        switch(f){case ProjectionField::Near:return out.near_depth;case ProjectionField::Far:return out.far_depth;
            case ProjectionField::InverseFar:return out.inverse_far;case ProjectionField::Flags:return out.flags;}
        __builtin_unreachable();
    };
    UpdateProjectionState([&](unsigned n){return matrix[n];},[&](ProjectionField f){return field(f);},
        [&](ProjectionField f,uint32_t value){field(f)=value;},precision);
    return out;
}
} // namespace xdk
