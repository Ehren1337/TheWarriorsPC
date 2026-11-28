#include "surface_transfer.h"
#include <stddef.h>
#include <string.h>
#include <stdatomic.h>
#ifdef _MSC_VER
#define RECOMP_PAIR_INLINE __forceinline
#else
#define RECOMP_PAIR_INLINE inline __attribute__((always_inline))
#endif
#if defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#endif
#if defined(RECOMP_SURFACE_AVX2) && defined(_MSC_VER)
#include <intrin.h>
#elif defined(RECOMP_SURFACE_AVX2)
#include <cpuid.h>
#endif
static int pair_valid(const void *dst,const void *a,const void *b,unsigned count,unsigned rotation) {
    return rotation<=24 && !(rotation&7) && (uint64_t)count*8<=SIZE_MAX && (!count || (dst && a && b));
}
static RECOMP_PAIR_INLINE unsigned pair_match_baseline(const uint8_t *guest,const uint8_t *a,
    const uint8_t *b,unsigned count,unsigned rotation)
{
    if(!pair_valid(guest,a,b,count,rotation))return 0;
    unsigned x=0,matches=3;
#if defined(_M_X64) || defined(__SSE2__)
    for(;count-x>=4;x+=4,a+=16,b+=16,guest+=32) {
        __m128i u=_mm_loadu_si128((const __m128i *)a);
        __m128i v=_mm_loadu_si128((const __m128i *)b);
        if(rotation) {
            u=_mm_or_si128(_mm_sll_epi32(u,_mm_cvtsi32_si128(rotation)),_mm_srl_epi32(u,_mm_cvtsi32_si128(32-rotation)));
            v=_mm_or_si128(_mm_sll_epi32(v,_mm_cvtsi32_si128(rotation)),_mm_srl_epi32(v,_mm_cvtsi32_si128(32-rotation)));
        }
        unsigned lo=(unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(
            _mm_unpacklo_epi32(u,v),_mm_loadu_si128((const __m128i *)guest)));
        unsigned hi=(unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(
            _mm_unpackhi_epi32(u,v),_mm_loadu_si128((const __m128i *)(guest+16))));
        unsigned equal=lo&hi;
        if((equal&0x0f0f)!=0x0f0f)matches&=~1u;
        if((equal&0xf0f0)!=0xf0f0)matches&=~2u;
        if(!matches)return 0;
    }
#endif
    for(;x<count;++x,a+=4,b+=4,guest+=8) {
        uint32_t u,v,g0,g1;memcpy(&u,a,4);memcpy(&v,b,4);
        memcpy(&g0,guest,4);memcpy(&g1,guest+4,4);
        if(rotation){u=(u<<rotation)|(u>>(32-rotation));v=(v<<rotation)|(v>>(32-rotation));}
        if(u!=g0)matches&=~1u;if(v!=g1)matches&=~2u;
        if(!matches)return 0;
    }
    return matches;
}

static RECOMP_PAIR_INLINE int pair_write_baseline(uint8_t *dst,const uint8_t *a,
    const uint8_t *b,unsigned count,unsigned rotation)
{
    if(!pair_valid(dst,a,b,count,rotation))return 0;
    unsigned x=0;
#if defined(_M_X64) || defined(__SSE2__)
    for(;count-x>=4;x+=4,a+=16,b+=16,dst+=32) {
        __m128i u=_mm_loadu_si128((const __m128i *)a);
        __m128i v=_mm_loadu_si128((const __m128i *)b);
        if(rotation) {
            u=_mm_or_si128(_mm_sll_epi32(u,_mm_cvtsi32_si128(rotation)),_mm_srl_epi32(u,_mm_cvtsi32_si128(32-rotation)));
            v=_mm_or_si128(_mm_sll_epi32(v,_mm_cvtsi32_si128(rotation)),_mm_srl_epi32(v,_mm_cvtsi32_si128(32-rotation)));
        }
        _mm_storeu_si128((__m128i *)dst,_mm_unpacklo_epi32(u,v));
        _mm_storeu_si128((__m128i *)(dst+16),_mm_unpackhi_epi32(u,v));
    }
#endif
    for(;x<count;++x,a+=4,b+=4,dst+=8) {
        uint32_t u,v;memcpy(&u,a,4);memcpy(&v,b,4);
        if(rotation){u=(u<<rotation)|(u>>(32-rotation));v=(v<<rotation)|(v>>(32-rotation));}
        memcpy(dst,&u,4);memcpy(dst+4,&v,4);
    }
    return 1;
}

unsigned recomp_surface_pair_match32_baseline(const uint8_t *guest,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation) {
    switch(rotation) {
    case 0:return pair_match_baseline(guest,a,b,count,0);
    case 8:return pair_match_baseline(guest,a,b,count,8);
    case 16:return pair_match_baseline(guest,a,b,count,16);
    case 24:return pair_match_baseline(guest,a,b,count,24);
    default:return 0;
    }
}
int recomp_surface_pair_write32_baseline(uint8_t *dst,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation) {
    switch(rotation) {
    case 0:return pair_write_baseline(dst,a,b,count,0);
    case 8:return pair_write_baseline(dst,a,b,count,8);
    case 16:return pair_write_baseline(dst,a,b,count,16);
    case 24:return pair_write_baseline(dst,a,b,count,24);
    default:return 0;
    }
}

#ifdef RECOMP_SURFACE_AVX2
void recomp_surface_pair_write32_avx2(uint8_t *,const uint8_t *,const uint8_t *,unsigned,unsigned);
unsigned recomp_surface_pair_match32_avx2(const uint8_t *,const uint8_t *,const uint8_t *,unsigned,unsigned);
static int cpu_avx2(void) {
#ifdef _MSC_VER
    int r[4];__cpuid(r,0);if(r[0]<7)return 0;
    __cpuidex(r,1,0);if((r[2]&0x1c000000)!=0x1c000000)return 0;
    if((_xgetbv(0)&6)!=6)return 0;
    __cpuidex(r,7,0);return (r[1]&(1<<5))!=0;
#else
    unsigned a,b,c,d;if(__get_cpuid_max(0,NULL)<7)return 0;
    __cpuid_count(1,0,a,b,c,d);if((c&0x1c000000)!=0x1c000000)return 0;
    unsigned lo,hi;__asm__ volatile("xgetbv":"=a"(lo),"=d"(hi):"c"(0));if((lo&6)!=6)return 0;
    __cpuid_count(7,0,a,b,c,d);return (b&(1u<<5))!=0;
#endif
}
#endif
int recomp_surface_pair_avx2(void) {
#ifdef RECOMP_SURFACE_AVX2
    _Static_assert(sizeof(atomic_uint)==4,"Surface dispatch state must remain four bytes");
    static atomic_uint state;unsigned n=atomic_load_explicit(&state,memory_order_relaxed);
    if(!n){n=cpu_avx2()?2:1;atomic_store_explicit(&state,n,memory_order_relaxed);}return n==2;
#else
    return 0;
#endif
}
int recomp_surface_pair_write32(uint8_t *dst,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation) {
    if(!pair_valid(dst,a,b,count,rotation))return 0;
#ifdef RECOMP_SURFACE_AVX2
    if(count>=8 && recomp_surface_pair_avx2()){recomp_surface_pair_write32_avx2(dst,a,b,count,rotation);return 1;}
#endif
    return recomp_surface_pair_write32_baseline(dst,a,b,count,rotation);
}
unsigned recomp_surface_pair_match32(const uint8_t *guest,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation) {
    if(!pair_valid(guest,a,b,count,rotation))return 0;
#ifdef RECOMP_SURFACE_AVX2
    if(count>=8 && recomp_surface_pair_avx2())return recomp_surface_pair_match32_avx2(guest,a,b,count,rotation);
#endif
    return recomp_surface_pair_match32_baseline(guest,a,b,count,rotation);
}
