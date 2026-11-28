#ifndef TEMP_COLOR_PACK_H
#define TEMP_COLOR_PACK_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#if defined(_M_IX86) || defined(_M_X64) || defined(__SSE2__)
#include <emmintrin.h>
#define TEMP_COLOR_PACK_SSE2 1
#endif
/* Borrowed four-lane color, upper/lower clamps and scale. Native color order is
 * RGBA; packed output is BGRA8. Preserve current rounding, sticky status and
 * raw [A,R,G,B] post-arithmetic lanes. No addresses, GPU vocabulary or ownership.
 * Callers supply valid spans. Inputs may overlap output: read all before writes.
 * Unmasked arithmetic and unverified non-SSE2 hosts reject without mutation. */
typedef struct {uint32_t bgra8,alpha_shifted;float rotated[4];} TempColorPack;
static inline int temp_color_pack_bgra8(TempColorPack *out,const float *rgba,
    const float *upper,const float *lower,const float *scale) {
    if(!out || !rgba || !upper || !lower || !scale ||
       (uintptr_t)out>UINTPTR_MAX-sizeof(*out) ||
       (uintptr_t)rgba>UINTPTR_MAX-16 || (uintptr_t)upper>UINTPTR_MAX-16 ||
       (uintptr_t)lower>UINTPTR_MAX-16 || (uintptr_t)scale>UINTPTR_MAX-16)return 0;
#ifdef TEMP_COLOR_PACK_SSE2
    if((_mm_getcsr()&0x1f80)!=0x1f80)return 0;
    __m128 value=_mm_loadu_ps(rgba);
    value=_mm_min_ps(value,_mm_loadu_ps(upper));
    value=_mm_max_ps(value,_mm_loadu_ps(lower));
    value=_mm_mul_ps(value,_mm_loadu_ps(scale));
    __m128i packed=_mm_cvtps_epi32(value);uint32_t lanes[4];
    _mm_storeu_si128((__m128i *)(void *)lanes,packed);
    TempColorPack result;
    result.alpha_shifted=lanes[3]<<24;
    result.bgra8=(lanes[0]<<16)|(lanes[1]<<8)|lanes[2]|result.alpha_shifted;
    _mm_storeu_ps(result.rotated,_mm_shuffle_ps(value,value,0x93));
    memcpy(out,&result,sizeof(result));return 1;
#else
    return 0;
#endif
}
#endif
