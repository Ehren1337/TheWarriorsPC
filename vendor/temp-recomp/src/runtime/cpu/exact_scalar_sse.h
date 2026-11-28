// Preserve scalar SSE source/destination order, including NaN payloads and the
// host MXCSR rounding/status. C++ arithmetic may commute even without fast-math.
// Register inputs avoid Clang materializing the memory alternative as stack spills.
#pragma once
#include <cstdint>
#include <cstring>
#if !defined(__SSE__) || !(defined(__clang__) || defined(__GNUC__))
#error Exact scalar SSE emission requires the supported Clang/GNU x86 SSE backend.
#endif
#define X86_EXACT_SCALAR(name,instruction) \
__attribute__((always_inline)) inline float name(float a,float b){ \
    __asm__ volatile(instruction " %1,%0":"+x"(a):"x"(b)); \
    return a; \
}
X86_EXACT_SCALAR(x86_sse_add_scalar,"addss")
X86_EXACT_SCALAR(x86_sse_sub_scalar,"subss")
X86_EXACT_SCALAR(x86_sse_mul_scalar,"mulss")
X86_EXACT_SCALAR(x86_sse_div_scalar,"divss")
X86_EXACT_SCALAR(x86_sse_sqrt_scalar,"sqrtss")
X86_EXACT_SCALAR(x86_sse_rsqrt_scalar,"rsqrtss")
#undef X86_EXACT_SCALAR

// The eight original predicates differ in quiet/signaling NaN behavior. A C++
// boolean comparison sequence cannot preserve every predicate's MXCSR effects.
template<unsigned Predicate>
__attribute__((always_inline)) inline uint32_t x86_sse_cmp_scalar(float a,float b){
    __asm__ volatile("cmpss %2,%1,%0":"+x"(a):"x"(b),"i"(Predicate&7));
    uint32_t bits;std::memcpy(&bits,&a,4);return bits;
}

// A C++ nearbyint/range-check/cast sequence loses conversion exceptions and
// performs extra work. Keep the actual SSE integer-indefinite, rounding and
// sticky-status behavior, including NaNs and out-of-range inputs.
__attribute__((always_inline)) inline int32_t x86_sse_cvt_i32(float v){
    int32_t out;__asm__ volatile("cvtss2si %1,%0":"=r"(out):"x"(v));return out;
}
__attribute__((always_inline)) inline int32_t x86_sse_cvtt_i32(float v){
    int32_t out;__asm__ volatile("cvttss2si %1,%0":"=r"(out):"x"(v));return out;
}
