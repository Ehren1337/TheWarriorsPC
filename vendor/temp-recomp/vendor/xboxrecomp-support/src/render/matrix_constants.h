#ifndef RECOMP_MATRIX_CONSTANTS_H
#define RECOMP_MATRIX_CONSTANTS_H
#include "lighting_constants.h"
/* Borrowed row-major matrix values. No source GPU encodings, game addresses,
 * object ownership or allocation. Copy/transpose preserve uninterpreted bits.
 * Product order explicitly specifies each column's four accumulation terms;
 * arithmetic NaNs reject before output mutation. Exact x86/x64 behavior is
 * tested separately; this is not floating-point certification for every ISA. */
static inline void recomp_matrix_copy(uint32_t output[16],const uint32_t source[16])
{uint32_t value[16];memcpy(value,source,sizeof(value));memcpy(output,value,sizeof(value));}
static inline void recomp_matrix_transpose(uint32_t output[16],const uint32_t source[16])
{uint32_t value[16];memcpy(value,source,sizeof(value));for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col)output[row*4+col]=value[col*4+row];}
static inline float recomp_matrix_add(float left,float right)
{
#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
    volatile float result=_mm_cvtss_f32(_mm_add_ss(_mm_set_ss(left),_mm_set_ss(right)));return result;
#else
    volatile float result=left+right;return result;
#endif
}
/* Optional tail receives the final row's third/fourth product vectors; it is
 * scratch output for an adapter ABI, not a retained matrix/resource pointer. */
static inline int recomp_matrix_product(float output[16],const float left[16],
    const float right[16],const unsigned char order[16],float tail[8])
{
    for(unsigned col=0;col<4;++col){unsigned seen=0;for(unsigned term=0;term<4;++term){unsigned i=order[col*4+term];if(i>=4 || (seen&(1u<<i)))return 0;seen|=1u<<i;}}
    for(unsigned i=0;i<16;++i)if(recomp_lighting_nan(left[i]) || recomp_lighting_nan(right[i]))return 0;
    float a[16],b[16],result[16],last[8];memcpy(a,left,sizeof(a));memcpy(b,right,sizeof(b));
    for(unsigned row=0;row<4;++row)for(unsigned col=0;col<4;++col){
        unsigned k=order[col*4];float sum=recomp_lighting_mul(a[row*4+k],b[k*4+col]);
        for(unsigned term=1;term<4;++term){k=order[col*4+term];float product=recomp_lighting_mul(a[row*4+k],b[k*4+col]);sum=recomp_matrix_add(sum,product);if(row==3 && term>=2)last[(term-2)*4+col]=product;}
        result[row*4+col]=sum;
    }
    memcpy(output,result,sizeof(result));if(tail)memcpy(tail,last,sizeof(last));return 1;
}
/* Rigid affine inverse: transpose the 3x3 rotation and negate translated
 * dot products. Preserve output row padding; this is not a general inverse.
 * Snapshot permits input/output overlap in the shared core. Tail, if supplied,
 * must be distinct from output; it receives the final dot sum and last product.
 * one_bits is copied, not evaluated. Arithmetic input NaNs reject atomically. */
static inline int recomp_matrix_rigid_inverse(uint32_t output[16],
    const uint32_t source[16],uint32_t one_bits,float tail[2])
{
    uint32_t bits[16];float a[16];memcpy(bits,source,sizeof(bits));memcpy(a,bits,sizeof(a));
    const unsigned used[12]={0,1,2,4,5,6,8,9,10,12,13,14};
    for(unsigned i=0;i<12;++i)if(recomp_lighting_nan(a[used[i]]))return 0;
    float sums[3],last=0;
    for(unsigned col=0;col<3;++col){
        float z=recomp_lighting_mul(a[col*4+2],a[14]);
        float x=recomp_lighting_mul(a[col*4],a[12]);
        float y=recomp_lighting_mul(a[col*4+1],a[13]);
        sums[col]=col==0?recomp_matrix_add(recomp_matrix_add(y,z),x):recomp_matrix_add(recomp_matrix_add(z,x),y);
        if(col==2)last=y;
    }
    uint32_t translation[3];for(unsigned col=0;col<3;++col){float negative=recomp_lighting_neg(sums[col]);memcpy(translation+col,&negative,4);}
    for(unsigned row=0;row<3;++row)for(unsigned col=0;col<3;++col)output[row*4+col]=bits[col*4+row];
    memcpy(output+12,translation,12);output[15]=one_bits;
    if(tail){tail[0]=sums[2];tail[1]=last;}return 1;
}
static inline float recomp_matrix_sub(float left,float right)
{
#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
    volatile float result=_mm_cvtss_f32(_mm_sub_ss(_mm_set_ss(left),_mm_set_ss(right)));return result;
#else
    volatile float result=left-right;return result;
#endif
}
/* Borrowed XYZW row-vector composition: apply left, then right. Quaternion
 * Hamilton product is right * left. Snapshot both operands to permit aliasing.
 * Preserve scalar accumulation order; reject arithmetic NaNs before mutation.
 * Optional tail must be distinct from output and receives the final dot sum
 * and X product needed by an ABI adapter. No game/GPU state or allocation. */
static inline int recomp_quaternion_compose_row(float output[4],const float left[4],
    const float right[4],float tail[2])
{
    float a[4],b[4],r[4];memcpy(a,left,sizeof(a));memcpy(b,right,sizeof(b));
    for(unsigned i=0;i<4;++i)if(recomp_lighting_nan(a[i]) || recomp_lighting_nan(b[i]))return 0;
    r[0]=recomp_matrix_add(recomp_matrix_add(recomp_matrix_sub(recomp_lighting_mul(a[0],b[3]),
        recomp_lighting_mul(a[1],b[2])),recomp_lighting_mul(a[2],b[1])),recomp_lighting_mul(a[3],b[0]));
    r[1]=recomp_matrix_add(recomp_matrix_sub(recomp_matrix_add(recomp_lighting_mul(b[2],a[0]),
        recomp_lighting_mul(a[1],b[3])),recomp_lighting_mul(a[2],b[0])),recomp_lighting_mul(b[1],a[3]));
    r[2]=recomp_matrix_add(recomp_matrix_sub(recomp_matrix_add(recomp_lighting_mul(b[2],a[3]),
        recomp_lighting_mul(a[2],b[3])),recomp_lighting_mul(b[1],a[0])),recomp_lighting_mul(a[1],b[0]));
    float x=recomp_lighting_mul(b[0],a[0]);
    float sum=recomp_matrix_add(recomp_matrix_add(recomp_lighting_mul(a[2],b[2]),recomp_lighting_mul(a[1],b[1])),x);
    r[3]=recomp_matrix_sub(recomp_lighting_mul(a[3],b[3]),sum);
    memcpy(output,r,sizeof(r));if(tail){tail[0]=sum;tail[1]=x;}return 1;
}
#endif
