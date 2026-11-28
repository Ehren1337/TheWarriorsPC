// Exact native packed SSE arithmetic for statically recompiled source code.
// C++/intrinsics may commute operands and change NaN payload selection.
// Register inputs avoid Clang materializing the memory alternative as stack spills.
#pragma once
#include "../x86_guest_context.h"
#include <cstring>
#include <xmmintrin.h>
#include <emmintrin.h>
#if !defined(__SSE__) || !(defined(__clang__) || defined(__GNUC__))
#error Exact packed SSE emission requires the supported Clang/GNU x86 SSE backend.
#endif
#define X86_EXACT_PACKED(name,instruction) \
__attribute__((always_inline)) inline X86Xmm name(X86Xmm a,X86Xmm b){ \
    __m128 x,y;std::memcpy(&x,&a,16);std::memcpy(&y,&b,16); \
    __asm__ volatile(instruction " %1,%0":"+x"(x):"x"(y)); \
    X86Xmm result;std::memcpy(&result,&x,16);return result; \
}
X86_EXACT_PACKED(x86_sse_add_packed,"addps")
X86_EXACT_PACKED(x86_sse_sub_packed,"subps")
X86_EXACT_PACKED(x86_sse_mul_packed,"mulps")
X86_EXACT_PACKED(x86_sse_div_packed,"divps")
X86_EXACT_PACKED(x86_sse_sqrt_packed,"sqrtps")
X86_EXACT_PACKED(x86_sse_rsqrt_packed,"rsqrtps")
#undef X86_EXACT_PACKED

template<unsigned Predicate>
__attribute__((always_inline)) inline X86Xmm x86_sse_cmp_packed(X86Xmm a,X86Xmm b){
    __m128 x,y;std::memcpy(&x,&a,16);std::memcpy(&y,&b,16);
    __asm__ volatile("cmpps %2,%1,%0":"+x"(x):"x"(y),"i"(Predicate&7));
    X86Xmm result;std::memcpy(&result,&x,16);return result;
}

// MMX PMADDWD has one defined wrapping case: two -32768*-32768 products.
// Use the SSE2 form for the same low64 bits without C++ signed overflow or
// entering the host's aliased MMX/x87 register state.
__attribute__((always_inline)) inline uint64_t x86_mmx_madd_words(uint64_t a,uint64_t b){
    __m128i x{},y{};std::memcpy(&x,&a,8);std::memcpy(&y,&b,8);
    __asm__ volatile("pmaddwd %1,%0":"+x"(x):"x"(y));
    uint64_t result;std::memcpy(&result,&x,8);return result;
}

// Paired float->MMX conversions read only64 source bits. Zero unused XMM lanes
// so the SSE2 form preserves one-instruction exception priority without touching
// host MMX/x87 tags or raising exceptions from unrelated high source lanes.
template<bool Truncate>
__attribute__((always_inline)) inline uint64_t x86_sse_cvt_pair(uint64_t bits){
    __m128 source{};std::memcpy(&source,&bits,8);__m128i converted;
    if constexpr(Truncate)__asm__ volatile("cvttps2dq %1,%0":"=x"(converted):"x"(source));
    else __asm__ volatile("cvtps2dq %1,%0":"=x"(converted):"x"(source));
    uint64_t out;std::memcpy(&out,&converted,8);return out;
}
