// CPU operations carried forward from the modified XboxXBERecomp runtime.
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
#pragma once
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

#if defined(__SSE4_2__)
#include <nmmintrin.h>
#endif

#include "../x86_guest_context.h"
#include "../guest_memory_layout.h"
#include "function_identity.h"
#include "exact_scalar_sse.h"
#include "exact_packed_sse.h"
#include "../normal_float_load.h"
#include "../x87_value_class.h"

typedef uint16_t __attribute__((aligned(1), may_alias)) x86_u16u;
typedef uint32_t __attribute__((aligned(1), may_alias)) x86_u32u;
typedef uint64_t __attribute__((aligned(1), may_alias)) x86_u64u;
typedef float __attribute__((aligned(1), may_alias)) x86_f32u;
typedef double __attribute__((aligned(1), may_alias)) x86_f64u;

#define X86_MEM8(a) (*(uint8_t*)(base + (uint32_t)(a)))
#define X86_MEM16(a) (*(x86_u16u*)(base + (uint32_t)(a)))
#define X86_MEM32(a) (*(x86_u32u*)(base + (uint32_t)(a)))
#define X86_MEM64(a) (*(x86_u64u*)(base + (uint32_t)(a)))
#define X86_MEMF32(a) (*(x86_f32u*)(base + (uint32_t)(a)))
#define X86_MEMF64(a) (*(x86_f64u*)(base + (uint32_t)(a)))
#define X86_PTR(T, a) ((T*)(base + (uint32_t)(a)))

#define X86_FUNC(name) extern "C" void name(X86Context& __restrict ctx, uint8_t* base)
#define X86_EXTERN_FUNC(name) extern "C" void name(X86Context& __restrict ctx, uint8_t* base)
// Windows x64 COFF can give the public fallback and implementation the same
// address. A linked strong definition still replaces the public entry.
#if defined(_WIN32) && defined(__clang__) && defined(__x86_64__)
#define X86_WEAK_FUNC(name, impl) \
    extern "C" void name(X86Context& __restrict ctx, uint8_t* base) __attribute__((weak, alias(#impl)));
#else
#define X86_WEAK_FUNC(name, impl) \
    extern "C" __attribute__((weak, noinline)) void name(X86Context& __restrict ctx, uint8_t* base) { impl(ctx, base); }
#endif
// A separately named default makes link-time helper overrides detectable.
#define X86_NATIVE_DEFAULT_FUNC(name, impl) \
    extern "C" __attribute__((noinline)) void __native_default_##name(X86Context& __restrict ctx,uint8_t* base){impl(ctx,base);} \
    extern "C" void name(X86Context& __restrict ctx,uint8_t* base) __attribute__((weak,alias("__native_default_" #name)));
// [xbe] trace: logs the caller and arguments on entry, eax on return
#define X86_TRACED_FUNC(name, impl, va)                                                                    \
    extern "C" __attribute__((weak, noinline)) void name(X86Context& __restrict ctx, uint8_t* base) {      \
        uint32_t x86_ret = x86_trace(ctx, va, 0);                                                         \
        impl(ctx, base);                                                                                  \
        x86_trace(ctx, va, x86_ret);                                                                      \
    }

#define X86_PUSH32(v)            \
    do {                         \
        uint32_t _v = (v);       \
        ctx.esp -= 4;            \
        X86_MEM32(ctx.esp) = _v; \
    } while (0)

#define X86_SAVE_FLAGS() (ctx.cf = cf, ctx.zf = zf, ctx.sf = sf, ctx.of = of, ctx.pf = pf)
#define X86_LOAD_FLAGS() uint32_t cf = ctx.cf, zf = ctx.zf, sf = ctx.sf, of = ctx.of, pf = ctx.pf
#define X86_BARRIER() __asm__ volatile("" ::: "memory")
#define X86_PARITY(r) ((uint32_t)(__builtin_parity((uint32_t)(r)&0xFF) ^ 1))

#define X87_ST(i) ctx.st[(ctx.top + (i)) & 7]

// Runtime services supplied by the host adapter.
void x86_icall(X86Context& ctx, uint8_t* base, uint32_t target);
void x86_resume(X86Context& ctx, uint8_t* base, const X86Resume& r);
// Guest coroutines that copy their stack (guest_coroutines.h): the scheduler's call that starts one, a call of a
// context-switch saver, and a return after a stack switch.
void x86_coroutine_call(X86Context& ctx, uint8_t* base, uint32_t target);
void x86_coroutine_point(X86Context& ctx, uint32_t continuation);
void x86_switch_ret(X86Context& ctx, uint8_t* base, uint32_t bytes);
void x86_kernel(X86Context& ctx, uint8_t* base, uint32_t ordinal);
[[noreturn]] void x86_trap(X86Context& ctx, uint32_t va, const char* what);
void x86_priv(X86Context& ctx, uint32_t va, const char* what);
void x86_debug_service(X86Context& ctx, uint32_t va);
uint32_t x86_trace(X86Context& ctx, uint32_t va, uint32_t ret);  // ret 0 on entry, returns the return address
uint64_t x86_rdtsc();
void x86_cpuid(X86Context& ctx);

inline void x87_push(X86Context& ctx, double v) {
    ctx.top = (ctx.top - 1) & 7;
    ctx.st[ctx.top] = v;
}
inline void x87_pop(X86Context& ctx) { ctx.top = (ctx.top + 1) & 7; }

namespace temp_recomp::cpu_policy {
// Latched once before guest execution;explicit0/unknown keep the integer path.
// No per-conversion logging,counters,host-control changes or allocations.
inline const bool native_normal_float_loads = [] {
    const char* value = std::getenv("TEMP_RECOMP_NATIVE_NORMAL_FLOAT_LOADS");
    return !value || !std::strcmp(value, "1");
}();
}

// Convert m32 operands without consulting or changing MXCSR. The stack still
// uses binary64, and guest x87 exception/status delivery is not implemented here.
__attribute__((noinline)) inline double x87_load32_integer(uint32_t raw) {
    __asm__ volatile("" : "+r"(raw));
    const uint64_t sign = uint64_t(raw >> 31) << 63;
    const unsigned exponent = (raw >> 23) & 255;
    const uint32_t mantissa = raw & 0x7fffffu;
    uint64_t bits;
    if (exponent == 255) {
        bits = sign | 0x7ff0000000000000ull;
        if (mantissa) bits |= (uint64_t(mantissa) << 29) | (uint64_t(1) << 51);
    } else if (exponent) {
        bits = sign | (uint64_t(exponent + 896) << 52) | (uint64_t(mantissa) << 29);
    } else if (mantissa) {
        const unsigned leading = 31u - unsigned(__builtin_clz(mantissa));
        bits = sign | (uint64_t(874 + leading) << 52) |
               ((uint64_t(mantissa) << (52 - leading)) & 0xfffffffffffffull);
    } else {
        bits = sign;
    }
    double value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

__attribute__((always_inline)) inline double x87_load32(uint32_t raw) {
    if (temp_recomp::cpu_policy::native_normal_float_loads) {
        double value;
        if (temp_recomp::TryNativeNormalFloatLoad(raw, value)) return value;
    }
    if ((raw & 0x7fffffffu) == 0) {
        const uint64_t bits = uint64_t(raw) << 32;
        double value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }
    return x87_load32_integer(raw);
}

// A previously loaded binary32 value widens exactly. Only NaNs acquire
// the quiet bit on the way from the guest memory operand to the x87 stack.
inline uint32_t x87_store_loaded32(const X86Context& ctx, uint32_t raw) {
    // Keep the pushed state observable if the following guest store faults.
    __asm__ volatile("" : : "m"(ctx) : "memory");
    return raw | ((raw & 0x7fffffffu) > 0x7f800000u ? 0x00400000u : 0u);
}

__attribute__((noinline)) inline uint32_t x87_store32_slow(uint64_t raw, unsigned rc) {
    const uint32_t sign = uint32_t(raw >> 32) & 0x80000000u;
    const unsigned exponent = unsigned((raw >> 52) & 2047);
    const uint64_t mantissa = raw & 0xfffffffffffffull;
    if (exponent == 2047)
        return sign | 0x7f800000u | (mantissa ? uint32_t(mantissa >> 29) | 0x400000u : 0);
    if (!exponent && !mantissa) return sign;
    const auto overflow = [&] {
        const bool infinity = rc == 0 || (rc == 1 && sign) || (rc == 2 && !sign);
        return sign | (infinity ? 0x7f800000u : 0x7f7fffffu);
    };
    if (exponent > 1150) return overflow();
    const uint64_t significand = mantissa | (exponent ? uint64_t(1) << 52 : 0);
    const unsigned shift = exponent >= 897 ? 29 : exponent ? 926 - exponent : 925;
    uint64_t integer = shift >= 64 ? 0 : significand >> shift;
    const uint64_t remainder = shift >= 64 ? significand : significand & ((uint64_t(1) << shift) - 1);
    if (remainder) {
        const bool nearest = shift < 64 && (remainder > (uint64_t(1) << (shift - 1)) ||
            (remainder == (uint64_t(1) << (shift - 1)) && (integer & 1)));
        const bool increment = rc == 0 ? nearest : rc == 1 ? bool(sign) : rc == 2 ? !sign : false;
        integer += increment;
    }
    if (exponent < 897) return sign | uint32_t(integer);
    unsigned out_exponent = exponent - 896;
    if (integer == (uint64_t(1) << 24)) { integer >>= 1; ++out_exponent; }
    if (out_exponent >= 255) return overflow();
    return sign | (out_exponent << 23) | (uint32_t(integer) & 0x7fffffu);
}

// Keep ordinary normal-range stores in the generated caller. A generic helper
// call per store was expensive in float-heavy code; exceptional ranges retain
// the same complete integer conversion above, with no SSE side effects.
__attribute__((always_inline)) inline uint32_t x87_store32(X86Context& ctx, double value) {
    uint64_t raw;
    std::memcpy(&raw, &value, sizeof(raw));
    __asm__ volatile("" : "+r"(raw));
    const uint64_t magnitude = raw & 0x7fffffffffffffffull;
    const unsigned exponent = unsigned(magnitude >> 52);
    const uint32_t sign = uint32_t(raw >> 32) & 0x80000000u;
    if (exponent - 897u >= 254u) {
        if (!magnitude) return sign;
        return x87_store32_slow(raw, (ctx.fcw >> 10) & 3);
    }
    uint32_t out = uint32_t((magnitude - 0x3800000000000000ull) >> 29);
    const uint32_t tail = uint32_t(raw) & 0x1fffffffu;
    if (!tail) return sign | out;
    const unsigned rc = (ctx.fcw >> 10) & 3;
    if (rc == 0) {
        // The carry rounds above half, and the low retained bit resolves ties.
        out += (tail + 0x0fffffffu + (out & 1)) >> 29;
    } else {
        out += rc != 3 && ((rc == 1) == bool(sign));
    }
    return sign | out;
}

// precision control: results round to 24 bits when the control word asks for it
inline double x87_prec(X86Context& ctx, double v) {
    if (ctx.fcw & 0x300) return v;
    // Keep both conversions inside the 24-bit branch. The compiler barrier
    // keeps surrounding state accesses ordered if a conversion traps.
    double rounded;
    __asm__ volatile("cvtsd2ss %1,%0\n\tcvtss2sd %0,%0"
                     : "=x"(rounded) : "x"(v) : "memory");
    return rounded;
}

// Report x87 conditions without consulting or changing host SSE state. IEEE
// binary64 bits preserve subnormal ordering even when MXCSR enables DAZ, and
// classifying NaNs in integers avoids unrelated SSE invalid exceptions.
// C0 bit 8, C1 bit 9 (cleared), C2 bit 10, C3 bit 14. Exception bits retain the
// existing partial status model; this does not implement precise x87 delivery.
inline void x87_compare(X86Context& ctx, double a, double b) {
    uint16_t condition;
#if defined(__SSE4_2__)
    const auto values = _mm_castpd_si128(_mm_set_pd(b, a));
    const auto magnitude = _mm_slli_epi64(values,1);
    // The sign-stripped magnitudes reach all unsigned values. Bias both
    // operands before a packed signed compare.
    const auto bias = _mm_set1_epi64x(INT64_MIN);
    const auto infinite = _mm_set1_epi64x(0x7fe0000000000000ll);
    const int nan = _mm_movemask_pd(_mm_castsi128_pd(
        _mm_cmpgt_epi64(_mm_xor_si128(magnitude,bias),infinite)));
    if (nan) condition = 0x4500;
    else {
        const auto bits = _mm_shuffle_epi32(values, _MM_SHUFFLE(3,3,1,1));
        const auto sign = _mm_srai_epi32(bits,31);
        auto keys = _mm_xor_si128(values,_mm_srli_epi64(sign,1));
        // Normalize either signed zero to the same ordering key.
        keys = _mm_andnot_si128(_mm_cmpeq_epi64(magnitude,_mm_setzero_si128()),keys);
        const auto swapped = _mm_shuffle_epi32(keys,_MM_SHUFFLE(1,0,3,2));
        const int less = _mm_movemask_pd(_mm_castsi128_pd(_mm_cmpgt_epi64(swapped,keys))) & 1;
        const int equal = _mm_movemask_pd(_mm_castsi128_pd(_mm_cmpeq_epi64(swapped,keys))) & 1;
        condition = uint16_t((less << 8) | (equal << 14));
    }
#else
    uint64_t x, y;
    std::memcpy(&x, &a, sizeof(x));
    std::memcpy(&y, &b, sizeof(y));
    __asm__ volatile("" : "+r"(x), "+r"(y));
    constexpr uint64_t sign = uint64_t(1) << 63;
    const uint64_t ax = x & ~sign, ay = y & ~sign;
    if (ax > 0x7ff0000000000000ull || ay > 0x7ff0000000000000ull) condition = 0x4500;
    else if (x == y || !(ax | ay)) condition = 0x4000;
    else {
        const uint64_t ox = (x & sign) ? ~x : x | sign;
        const uint64_t oy = (y & sign) ? ~y : y | sign;
        condition = ox < oy ? 0x0100 : 0;
    }
#endif
    ctx.fsw = uint16_t((ctx.fsw & ~0x4700) | condition);
}

// TOP lives in status word bits 11 to 13
inline uint16_t x87_status(X86Context& ctx) { return uint16_t((ctx.fsw & ~0x3800) | ((ctx.top & 7) << 11)); }

inline double x87_round(X86Context& ctx, double v) {
    // Guest x87 RC is independent of both host MXCSR RC and its DAZ/FTZ bits.
    // Work on the binary64 representation so even subnormal inputs keep their
    // sign and directed-rounding behavior without changing host SSE status.
    uint64_t bits;std::memcpy(&bits,&v,8);
    // Keep integer classification: Clang can otherwise fold a zero-bit test
    // back into an SSE floating comparison, which treats DAZ subnormals as zero.
    __asm__("":"+r"(bits));
    const unsigned exponent=unsigned((bits>>52)&0x7ff),mode=(ctx.fcw>>10)&3;
    if(exponent==0x7ff){
        // x87 quiets a signaling NaN without modifying SSE control/status.
        // A host nearbyint can raise an unrelated SSE invalid exception.
        if(bits&0xfffffffffffffull)bits|=uint64_t(1)<<51;
        double out;std::memcpy(&out,&bits,8);return out;
    }
    if(exponent>=1075)return v; // already integral
    const uint64_t sign=bits&(uint64_t(1)<<63),magnitude=bits&~(uint64_t(1)<<63);
    if(!magnitude)return v;
    auto value=[](uint64_t raw){double out;std::memcpy(&out,&raw,8);return out;};
    if(exponent<1023){
        const bool increment=mode==0?(exponent==1022&&(bits&0xfffffffffffffull)!=0):mode==1?bool(sign):mode==2?!sign:false;
        return value(sign|(increment?0x3ff0000000000000ull:0));
    }
    const unsigned fractional_bits=1075-exponent;
    const uint64_t unit=uint64_t(1)<<fractional_bits,mask=unit-1,remainder=bits&mask;
    if(!remainder)return v;
    const uint64_t whole=bits&~mask;
    const bool increment=mode==0?(remainder>unit/2||(remainder==unit/2&&((whole>>fractional_bits)&1))):mode==1?bool(sign):mode==2?!sign:false;
    return value(whole+(increment?unit:0));
}

// Conversion through host SSE must not add SSE exceptions to an x87 operation.
// Classify binary64 bits before rounding/casting: Clang can speculate a guarded
// C++ cast and raise invalid on an input which should return integer indefinite.
// Guest x87 RC stays independent of MXCSR. This retains the existing binary64
// model; full x87 status/80bit/unmasked-exception delivery are separate concerns.
template<class T, bool PreferNearest = false>inline T x87_to_integer(X86Context&ctx,double v){
    static_assert(std::is_integral_v<T>&&std::is_signed_v<T>&&(sizeof(T)==2||sizeof(T)==4||sizeof(T)==8));
    uint64_t bits;std::memcpy(&bits,&v,8);__asm__("":"+r"(bits));
    constexpr unsigned limit=1023+sizeof(T)*8-1;
    // Includes NaN/Inf and either signed boundary. Valid negative minimum and
    // out-of-range integer indefinite have the same returned representation.
    const unsigned exponent = unsigned((bits >> 52) & 0x7ff);
    if (exponent >= limit) return std::numeric_limits<T>::min();
#if defined(__SSE4_1__) && defined(__x86_64__)
    constexpr unsigned bias = 1023;
    constexpr unsigned integral_exponent = bias + 52;
    if constexpr (sizeof(T) == 4) {
        if ((ctx.fcw & 0xc00) == 0xc00) {
            // Truncation only needs the integer part of the significand.
            // The exponent guard above keeps the positive magnitude in range.
            if (exponent < bias) return 0;
            constexpr uint64_t leading = uint64_t(1) << 52;
            const uint64_t significand = (bits & (leading - 1)) | leading;
            const auto magnitude = static_cast<int32_t>(significand >> (integral_exponent - exponent));
            return bits >> 63 ? -magnitude : magnitude;
        }
    }
    if (exponent < bias) {
        // Directed rounding of signed subnormals depends on their original
        // bits. Classify small magnitudes in integer registers.
        const unsigned mode = (ctx.fcw >> 10) & 3;
        const bool negative = (bits >> 63) != 0;
        const uint64_t magnitude = bits & 0x7fffffffffffffffull;
        const bool round_to_one = mode == 0 ? magnitude > 0x3fe0000000000000ull
                                             : magnitude != 0 && mode == (negative ? 1u : 2u);
        return round_to_one ? (negative ? T(-1) : T(1)) : T(0);
    }
    if constexpr (PreferNearest) {
        static_assert(sizeof(T) == 8);
        // The compiler selects this for an integer spill followed by a
        // reload. For nearest rounding, skip the fractional-bit test on a
        // normal, in-range value. The immediate suppresses SSE inexact.
        if (exponent < integral_exponent && (ctx.fcw & 0xc00) == 0) {
            int64_t rounded;
            __asm__ volatile("roundsd $8,%0,%0" : "+x"(v));
            __asm__ volatile("cvttsd2si %1,%0" : "=r"(rounded) : "x"(v));
            return rounded;
        }
    }
    if (exponent < integral_exponent && (bits & ((uint64_t(1) << (integral_exponent - exponent)) - 1)) != 0) {
        // Bit 3 suppresses the precision exception. Bit 2 is zero, so the
        // immediate supplies the rounding mode independently of MXCSR.
        switch ((ctx.fcw >> 10) & 3) {
            case 0: __asm__ volatile("roundsd $8,%0,%0" : "+x"(v)); break;
            case 1: __asm__ volatile("roundsd $9,%0,%0" : "+x"(v)); break;
            case 2: __asm__ volatile("roundsd $10,%0,%0" : "+x"(v)); break;
            case 3: __asm__ volatile("roundsd $11,%0,%0" : "+x"(v)); break;
        }
    }
    // For narrow destinations use a wider signed conversion. A rounded
    // result just outside the guest range is still exact in that register.
    using Wide = std::conditional_t<sizeof(T) == 2, int32_t, int64_t>;
    Wide result;
    __asm__ volatile("cvttsd2si %1,%0" : "=r"(result) : "x"(v));
    if constexpr (sizeof(T) < 8) {
        if (result < std::numeric_limits<T>::min() || result > std::numeric_limits<T>::max())
            return std::numeric_limits<T>::min();
    }
    return static_cast<T>(result);
#else
    const double rounded=x87_round(ctx,v);
    if constexpr(sizeof(T)<8){
        // Rounding can carry a fractional 16/32bit input up to its boundary.
        // Binary64 inputs near the 64bit boundary are already integral.
        std::memcpy(&bits,&rounded,8);__asm__("":"+r"(bits));
        if(((bits>>52)&0x7ff)>=limit)return std::numeric_limits<T>::min();
    }
    // Already integral and in range, so CVTT is exact and changes no SSE flags.
    // Keep it volatile and behind the checks to prevent speculative conversion.
    if constexpr(sizeof(T)==8){int64_t out;__asm__ volatile("cvttsd2si %1,%0":"=r"(out):"x"(rounded));return out;}
    else{int32_t out;__asm__ volatile("cvttsd2si %1,%0":"=r"(out):"x"(rounded));return T(out);}
#endif
}
inline int32_t x87_to_i32(X86Context&ctx,double v){return x87_to_integer<int32_t>(ctx,v);}
inline int16_t x87_to_i16(X86Context&ctx,double v){return x87_to_integer<int16_t>(ctx,v);}
inline int64_t x87_to_i64(X86Context&ctx,double v){return x87_to_integer<int64_t>(ctx,v);}
inline int64_t x87_to_i64_before_reload(X86Context& ctx, double value) {
    return x87_to_integer<int64_t, true>(ctx, value);
}

inline double x87_load80(const uint8_t* p) {
    uint64_t mant;
    uint16_t se;
    std::memcpy(&mant, p, 8);
    std::memcpy(&se, p + 8, 2);
    int sign = se >> 15;
    int exp = se & 0x7FFF;
    double v;
    if (exp == 0 && mant == 0) v = 0.0;
    else if (exp == 0x7FFF) v = (mant << 1) ? NAN : INFINITY;
    else v = std::ldexp(double(mant), exp - 16383 - 63);
    return sign ? -v : v;
}

inline void x87_store80(uint8_t* p, double v) {
    uint64_t mant = 0;
    uint16_t se = std::signbit(v) ? 0x8000 : 0;
    double a = std::fabs(v);
    if (std::isnan(v)) {
        se |= 0x7FFF;
        mant = 0xC000000000000000ull;
    } else if (std::isinf(v)) {
        se |= 0x7FFF;
        mant = 0x8000000000000000ull;
    } else if (a != 0.0) {
        int e;
        double m = std::frexp(a, &e);  // a = m * 2^e, m in [0.5,1)
        mant = uint64_t(std::ldexp(m, 64));
        se |= uint16_t(e - 1 + 16383);
    }
    std::memcpy(p, &mant, 8);
    std::memcpy(p + 8, &se, 2);
}

inline uint32_t x87_examine(X86Context& ctx) {
    uint64_t raw;
    std::memcpy(&raw, &X87_ST(0), sizeof(raw));
    ctx.fsw = uint16_t((ctx.fsw & ~0x4700) | temp_recomp::X87ClassForBinary64(raw));
    return 0;
}

inline float sse_min(float a, float b) { return a < b ? a : b; }
inline float sse_max(float a, float b) { return a > b ? a : b; }

inline uint32_t sse_cmp(float a, float b, int pred) {
    bool r;
    switch (pred & 7) {
        case 0: r = a == b; break;
        case 1: r = a < b; break;
        case 2: r = a <= b; break;
        case 3: r = std::isnan(a) || std::isnan(b); break;
        case 4: r = !(a == b); break;
        case 5: r = !(a < b); break;
        case 6: r = !(a <= b); break;
        default: r = !(std::isnan(a) || std::isnan(b)); break;
    }
    return r ? 0xFFFFFFFFu : 0u;
}

inline int32_t sse_cvt(float v) {
    return x86_sse_cvt_i32(v);
}
inline int32_t sse_cvtt(float v) {
    return x86_sse_cvtt_i32(v);
}

template <typename T>
constexpr T sat(int64_t v) {
    constexpr int64_t lo = std::numeric_limits<T>::min(), hi = std::numeric_limits<T>::max();
    return T(v < lo ? lo : v > hi ? hi : v);
}
static_assert(sat<int16_t>(-300) == -300 && sat<int16_t>(40000) == 32767 && sat<int8_t>(-5) == -5);

// lane wise helpers on 64 bit MMX values
template <typename T, typename F>
inline uint64_t mmx_map2(uint64_t a, uint64_t b, F f) {
    constexpr int n = 8 / sizeof(T);
    T x[n], y[n], r[n];
    std::memcpy(x, &a, 8);
    std::memcpy(y, &b, 8);
    for (int i = 0; i < n; i++) r[i] = T(f(x[i], y[i]));
    uint64_t out;
    std::memcpy(&out, r, 8);
    return out;
}

// rep movs: element by element semantics, fast path when the ranges cannot interfere
inline void x86_rep_movs(X86Context& ctx, uint8_t* base, uint32_t w) {
    uint32_t n = ctx.ecx;
    if (!n) return;
    // A host bulk copy is linear. Guest cursors wrap modulo32bits between
    // elements,so neither a truncated product nor a wrapping span is bulk-safe.
    const uint64_t extent = uint64_t(n) * w;
    constexpr uint64_t window = uint64_t(1) << 32;
    const uint64_t highest_end = uint64_t((std::max)(ctx.esi, ctx.edi)) + extent;
    if (!ctx.df && extent <= UINT32_MAX && highest_end <= window &&
        (ctx.edi - ctx.esi >= extent || ctx.edi <= ctx.esi) &&
        (highest_end <= mem::kWriteCombineBase ||
         !mem::GuestRamAliasesOverlap(ctx.esi, ctx.edi, uint32_t(extent)))) {
        const uint32_t bytes = uint32_t(extent);
        std::memmove(base + ctx.edi, base + ctx.esi, bytes);
        ctx.esi += bytes;
        ctx.edi += bytes;
        ctx.ecx = 0;
        return;
    }
    int32_t d = ctx.df ? -int32_t(w) : int32_t(w);
    for (; n; n--) {
        // Load a whole element before its store. Stores through one RAM view
        // can change the next load through the other view.
        switch (w) {
            case 1: X86_MEM8(ctx.edi) = X86_MEM8(ctx.esi); break;
            case 2: X86_MEM16(ctx.edi) = X86_MEM16(ctx.esi); break;
            case 4: X86_MEM32(ctx.edi) = X86_MEM32(ctx.esi); break;
            default: std::memmove(base + ctx.edi, base + ctx.esi, w); break;
        }
        X86_BARRIER();
        ctx.esi += d;
        ctx.edi += d;
    }
    ctx.ecx = 0;
}

inline void x86_rep_stos(X86Context& ctx, uint8_t* base, uint32_t w) {
    uint32_t n = ctx.ecx;
    if (!n) return;
    // Host memset is linear; guest element cursors wrap modulo32bits. A fill
    // ending exactly at the window boundary is safe, but crossing it is not.
    if (!ctx.df && w == 1 && uint64_t(n) <= (uint64_t(1) << 32) - ctx.edi) {
        std::memset(base + ctx.edi, uint8_t(ctx.eax), n);
        ctx.edi += n;
        ctx.ecx = 0;
        return;
    }
    // Multi-byte repeated-byte stores can use a native bulk clear/fill. Keep
    // element execution for reverse direction,other patterns and 32-bit wraps.
    // Use 64-bit extent arithmetic before converting the final guest cursor.
    if (!ctx.df && n >= 16 && (w == 2 || w == 4)) {
        const uint32_t byte = ctx.eax & 0xff;
        const uint32_t pattern = byte * (w == 2 ? 0x101u : 0x1010101u);
        const uint32_t value = w == 2 ? ctx.eax & 0xffff : ctx.eax;
        const uint64_t bytes = uint64_t(n) * w;
        if (value == pattern && bytes <= (uint64_t(1) << 32) - ctx.edi) {
            std::memset(base + ctx.edi, int(byte), size_t(bytes));
            ctx.edi += uint32_t(bytes);
            ctx.ecx = 0;
            return;
        }
    }
    int32_t d = ctx.df ? -int32_t(w) : int32_t(w);
    uint32_t v = ctx.eax;
    for (; n; n--) {
        std::memcpy(base + ctx.edi, &v, w);
        ctx.edi += d;
    }
    ctx.ecx = 0;
}
