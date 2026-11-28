#ifndef RECOMP_LIGHTING_CONSTANTS_H
#define RECOMP_LIGHTING_CONSTANTS_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
#include <xmmintrin.h>
#endif
/* Native borrowed lighting values. No game addresses, source GPU registers,
 * commands, allocation or retained pointers. Output must not overlap inputs.
 * Explicit scalar operations preserve binary32 order and +0 subtraction.
 * NaN arithmetic inputs reject without changing output. Position bits copy
 * unchanged, including NaNs. Other exact arithmetic behavior
 * is validated on x86/x64 only, not every platform.
 */
typedef struct {float color[3],direction[3];} RecompDirectionalLight;
typedef struct {float position[3],radius,color[3],reserved;} RecompPointLight;
static inline int recomp_lighting_nan(float value)
{uint32_t bits;memcpy(&bits,&value,4);return (bits&0x7fffffffu)>0x7f800000u;}
static inline float recomp_lighting_mul(float left,float right)
{
#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
    volatile float result=_mm_cvtss_f32(_mm_mul_ss(_mm_set_ss(left),_mm_set_ss(right)));
#else
    volatile float result=left*right;
#endif
    return result;
}
static inline float recomp_lighting_neg(float value)
{
#if defined(_M_IX86) || defined(_M_X64) || defined(__i386__) || defined(__x86_64__)
    return _mm_cvtss_f32(_mm_sub_ss(_mm_setzero_ps(),_mm_set_ss(value)));
#else
    volatile float result=0.0f-value;return result;
#endif
}
/* Two float4 uniforms per directional light: material-scaled color and
 * negated direction. Their W values are explicit native caller inputs. */
static inline int recomp_directional_light_constants(float output[24],
    const RecompDirectionalLight lights[3],const float diffuse[3],float color_w)
{
    /* Host/reference NaN payload preference can differ. Reject exceptional
     * source values before touching output; caller retains its exact policy. */
    if(recomp_lighting_nan(color_w))return 0;
    for(size_t c=0;c<3;++c)if(recomp_lighting_nan(diffuse[c]))return 0;
    for(size_t l=0;l<3;++l)for(size_t c=0;c<3;++c)
        if(recomp_lighting_nan(lights[l].color[c]) || recomp_lighting_nan(lights[l].direction[c]))return 0;
    for(size_t light=0;light<3;++light) {
        for(size_t component=0;component<3;++component) {
            output[light*8+component]=recomp_lighting_mul(lights[light].color[component],diffuse[component]);
            output[light*8+4+component]=recomp_lighting_neg(lights[light].direction[component]);
        }
        output[light*8+3]=color_w;output[light*8+7]=0.0f;
    }
    return 1;
}
/* Three float4 uniforms per point light: position/radius squared, diffuse
 * color, and scaled specular color. The component-specific multiplication
 * order is deliberate; reordered NaNs can have different payload bits. */
static inline int recomp_point_light_constants(float output[24],
    const RecompPointLight lights[2],const float diffuse[3],const float specular[3],float scale)
{
    if(recomp_lighting_nan(scale))return 0;
    for(size_t c=0;c<3;++c)if(recomp_lighting_nan(diffuse[c]) || recomp_lighting_nan(specular[c]))return 0;
    for(size_t l=0;l<2;++l) {
        if(recomp_lighting_nan(lights[l].radius))return 0;
        for(size_t c=0;c<3;++c)if(recomp_lighting_nan(lights[l].color[c]))return 0;
    }
    for(size_t light=0;light<2;++light) {
        for(size_t component=0;component<3;++component) {
            memcpy(output+light*12+component,lights[light].position+component,sizeof(float));
            output[light*12+4+component]=recomp_lighting_mul(lights[light].color[component],diffuse[component]);
            float product=component==1?recomp_lighting_mul(specular[component],lights[light].color[component]):
                recomp_lighting_mul(lights[light].color[component],specular[component]);
            output[light*12+8+component]=recomp_lighting_mul(product,scale);
        }
        output[light*12+3]=recomp_lighting_mul(lights[light].radius,lights[light].radius);
        output[light*12+7]=0.0f;output[light*12+11]=0.0f;
    }
    return 1;
}
#endif
