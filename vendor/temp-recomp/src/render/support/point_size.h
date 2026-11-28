// Explicit native point diameter. Integer bit operations preserve caller FP status.
#ifndef RECOMP_POINT_SIZE_H
#define RECOMP_POINT_SIZE_H
#include <stdint.h>
#include <string.h>
typedef struct {uint32_t diameter_bits;} RecompPointSize;
static inline int recomp_point_size_valid(RecompPointSize s){return s.diameter_bits<=0x46800000u;}
// Compatibility import only: the original nine-bit field uses eighth-pixel units.
static inline int recomp_point_size_from_eighths(uint32_t n,RecompPointSize *out){
    if(!out || n>511)return 0;
    uint32_t v=0;
    if(n){unsigned high=0;for(uint32_t x=n;x>1;x>>=1)++high;
        v=((high+124u)<<23)|((n-(1u<<high))<<(23-high));}
    out->diameter_bits=v;return 1;
}
static inline int recomp_point_size_eighths(RecompPointSize s,uint32_t *out){
    uint32_t bits=s.diameter_bits;if(!out || bits>0x427f8000u)return 0;
    if(!bits){*out=0;return 1;}
    unsigned exponent=bits>>23;if(exponent<124 || exponent>132)return 0;
    unsigned shift=147-exponent;uint32_t mantissa=(bits&0x7fffffu)|0x800000u;
    if(mantissa&((1u<<shift)-1))return 0;
    uint32_t n=mantissa>>shift;if(n>511)return 0;*out=n;return 1;
}
// Logical fixed-size policy only; smoothing/attenuation and raster rounding are separate.
static inline int recomp_point_size_resolve(RecompPointSize s,uint32_t *out_bits){
    if(!out_bits || !recomp_point_size_valid(s))return 0;
    *out_bits=s.diameter_bits?s.diameter_bits:0x3f800000u;return 1;
}
#endif
