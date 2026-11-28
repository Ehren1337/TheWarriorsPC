/* Isolated AVX2 compilation unit. Caller proves CPU/OS support and row bounds. */
#include "surface_transfer.h"
#include <immintrin.h>
#include <string.h>
static __m256i rotate(__m256i v,unsigned bits) {
    if(!bits)return v;
    return _mm256_or_si256(_mm256_sllv_epi32(v,_mm256_set1_epi32(bits)),
        _mm256_srlv_epi32(v,_mm256_set1_epi32(32-bits)));
}
void recomp_surface_pair_write32_avx2(uint8_t *dst,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation) {
    unsigned x=0;
    for(;count-x>=8;x+=8,a+=32,b+=32,dst+=64) {
        __m256i u=rotate(_mm256_loadu_si256((const __m256i *)a),rotation);
        __m256i v=rotate(_mm256_loadu_si256((const __m256i *)b),rotation);
        __m256i lo=_mm256_unpacklo_epi32(u,v),hi=_mm256_unpackhi_epi32(u,v);
        _mm256_storeu_si256((__m256i *)dst,_mm256_permute2x128_si256(lo,hi,0x20));
        _mm256_storeu_si256((__m256i *)(dst+32),_mm256_permute2x128_si256(lo,hi,0x31));
    }
    _mm256_zeroupper();
    recomp_surface_pair_write32_baseline(dst,a,b,count-x,rotation);
}
unsigned recomp_surface_pair_match32_avx2(const uint8_t *guest,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation) {
    unsigned x=0,matches=3;
    for(;count-x>=8;x+=8,a+=32,b+=32,guest+=64) {
        __m256i u=rotate(_mm256_loadu_si256((const __m256i *)a),rotation);
        __m256i v=rotate(_mm256_loadu_si256((const __m256i *)b),rotation);
        __m256i lo=_mm256_unpacklo_epi32(u,v),hi=_mm256_unpackhi_epi32(u,v);
        unsigned l=(unsigned)_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_permute2x128_si256(lo,hi,0x20),_mm256_loadu_si256((const __m256i *)guest)));
        unsigned h=(unsigned)_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_permute2x128_si256(lo,hi,0x31),_mm256_loadu_si256((const __m256i *)(guest+32))));
        unsigned equal=l&h;
        if((equal&0x0f0f0f0fu)!=0x0f0f0f0fu)matches&=~1u;
        if((equal&0xf0f0f0f0u)!=0xf0f0f0f0u)matches&=~2u;
        if(!matches){_mm256_zeroupper();return 0;}
    }
    _mm256_zeroupper();
    return matches&recomp_surface_pair_match32_baseline(guest,a,b,count-x,rotation);
}
