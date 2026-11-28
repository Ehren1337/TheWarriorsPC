#pragma once
#include <bit>
#include <cstdint>
namespace temp_recomp {
// Integer NaN selection follows the x87 source-class/significand rules. Equal
// payloads with opposite signs use positive sign as this model's stable tie.
// Existing binary64 arithmetic/host SSE environment and partial x87 status
// remain;this is not80bit or precise guest-exception emulation.
inline double ScalarNaNResult(double left,double right){
    constexpr uint64_t magnitude=0x7fffffffffffffffull,infinity=0x7ff0000000000000ull,quiet=0x8000000000000ull;
    const uint64_t a=std::bit_cast<uint64_t>(left),b=std::bit_cast<uint64_t>(right);
    const auto ax=a&magnitude,bx=b&magnitude;uint64_t chosen;
    if(ax<=infinity)chosen=b;
    else if(bx<=infinity)chosen=a;
    else if(bool(a&quiet)!=bool(b&quiet))chosen=(a&quiet)?a:b;
    else if(ax!=bx)chosen=ax>bx?a:b;
    else chosen=a<b?a:b;
    return std::bit_cast<double>(chosen|quiet);
}
enum class ScalarOperation {Add,Subtract,Multiply,Divide};
template<ScalarOperation Operation>__attribute__((always_inline)) inline double ScalarRawArithmetic(double left,double right){
    if constexpr(Operation==ScalarOperation::Add)__asm__ volatile("addsd %1,%0":"+x"(left):"x"(right));
    if constexpr(Operation==ScalarOperation::Subtract)__asm__ volatile("subsd %1,%0":"+x"(left):"x"(right));
    if constexpr(Operation==ScalarOperation::Multiply)__asm__ volatile("mulsd %1,%0":"+x"(left):"x"(right));
    if constexpr(Operation==ScalarOperation::Divide)__asm__ volatile("divsd %1,%0":"+x"(left):"x"(right));
    return left;
}
__attribute__((cold,noinline)) inline double ScalarNaNArithmetic(ScalarOperation operation,double left,double right){
    // Execute the original host operation too:exception priority differs from
    // floating comparisons,for example a denormal numerator divided by zero.
    switch(operation){
    case ScalarOperation::Add:ScalarRawArithmetic<ScalarOperation::Add>(left,right);break;
    case ScalarOperation::Subtract:ScalarRawArithmetic<ScalarOperation::Subtract>(left,right);break;
    case ScalarOperation::Multiply:ScalarRawArithmetic<ScalarOperation::Multiply>(left,right);break;
    case ScalarOperation::Divide:ScalarRawArithmetic<ScalarOperation::Divide>(left,right);break;
    }
    return ScalarNaNResult(left,right);
}
template<ScalarOperation Operation>__attribute__((always_inline)) inline double ScalarArithmetic(double left,double right){
    uint64_t a=std::bit_cast<uint64_t>(left),b=std::bit_cast<uint64_t>(right);
    // Keep classification in integers;LLVM must not replace it with a compare
    // that consults DAZ or raises an extra denormal SSE exception.
    __asm__("":"+r"(a),"+r"(b));
    if(__builtin_expect((a<<1)>0xffe0000000000000ull||(b<<1)>0xffe0000000000000ull,false))
        return ScalarNaNArithmetic(Operation,left,right);
    return ScalarRawArithmetic<Operation>(left,right);
}
__attribute__((always_inline)) inline double ScalarAdd(double l,double r){return ScalarArithmetic<ScalarOperation::Add>(l,r);}
__attribute__((always_inline)) inline double ScalarSubtract(double l,double r){return ScalarArithmetic<ScalarOperation::Subtract>(l,r);}
__attribute__((always_inline)) inline double ScalarMultiply(double l,double r){return ScalarArithmetic<ScalarOperation::Multiply>(l,r);}
__attribute__((always_inline)) inline double ScalarDivide(double l,double r){return ScalarArithmetic<ScalarOperation::Divide>(l,r);}
// The emitter supplies the exact once-read m32 bytes and their decoded double
// operand. If that operand is not a NaN,there cannot be two competing NaNs;
// the native instruction already supplies the complete result/status behavior.
template<ScalarOperation Operation>__attribute__((always_inline)) inline double ScalarArithmeticM32(double left,double right,uint32_t raw){
    __asm__("":"+r"(raw));
    if(__builtin_expect((raw&0x7fffffffu)>0x7f800000u,false))return ScalarNaNArithmetic(Operation,left,right);
    return ScalarRawArithmetic<Operation>(left,right);
}
__attribute__((always_inline)) inline double ScalarAddM32(double l,double r,uint32_t raw){return ScalarArithmeticM32<ScalarOperation::Add>(l,r,raw);}
__attribute__((always_inline)) inline double ScalarSubtractM32(double l,double r,uint32_t raw){return ScalarArithmeticM32<ScalarOperation::Subtract>(l,r,raw);}
__attribute__((always_inline)) inline double ScalarMultiplyM32(double l,double r,uint32_t raw){return ScalarArithmeticM32<ScalarOperation::Multiply>(l,r,raw);}
__attribute__((always_inline)) inline double ScalarDivideM32(double l,double r,uint32_t raw){return ScalarArithmeticM32<ScalarOperation::Divide>(l,r,raw);}
}
