#ifndef RECOMP_SAMPLER_BINDING_H
#define RECOMP_SAMPLER_BINDING_H
#include <float.h>
#include "render_state.h"
/* Sampling layout is separate from ordinary filtering and image ownership.
 * The staggered two-column layout uses the existing resolve implementation;
 * it does not promise original-console filter weights. */
typedef enum { RECOMP_SAMPLING_DEFAULT, RECOMP_SAMPLING_STAGGERED_2X1 } RecompSamplingPattern;
/* Deferred native sampling request. Image mip residency is supplied at draw
 * time; no source registers, guest pointers, resources or owned storage. */
typedef struct {
    uint32_t address_u,address_v,address_w,min_filter,mag_filter,mip_filter;
    uint32_t uses_mips,image_enabled;
    float first_lod,last_lod,lod_bias;
} RecompSamplerBinding;
static inline int recomp_sampler_binding_valid(const RecompSamplerBinding *s)
{
    return s && s->address_u<=RECOMP_ADDRESS_CLAMP && s->address_v<=RECOMP_ADDRESS_CLAMP &&
        s->address_w<=RECOMP_ADDRESS_CLAMP && s->min_filter<=1 && s->mag_filter<=1 && s->mip_filter<=1 &&
        s->uses_mips<=1 && s->image_enabled<=1 && s->first_lod>=0 && s->first_lod<=FLT_MAX &&
        s->last_lod>=0 && s->last_lod<=FLT_MAX && s->lod_bias>=-FLT_MAX && s->lod_bias<=FLT_MAX;
}
static inline int recomp_sampler_binding_resolve(const RecompSamplerBinding *s,uint32_t image_levels,int force_point,RecompSamplerState *out)
{
    if(!out || !recomp_sampler_binding_valid(s) || image_levels>32)return 0;
    if(!image_levels)image_levels=1;
    float last=(float)(image_levels-1);
    RecompSamplerState v={s->address_u,s->address_v,s->address_w,s->min_filter,s->mag_filter,s->mip_filter,0,0,s->lod_bias};
    if(s->uses_mips && !force_point) {
        v.min_lod=s->first_lod<last?s->first_lod:last;
        v.max_lod=s->last_lod<v.min_lod?v.min_lod:s->last_lod>last?last:s->last_lod;
    }
    if(force_point)v.min_filter=v.mag_filter=v.mip_filter=0;
    *out=v;return 1;
}
/* A control update changes enable/LOD bounds only. Native callers may use it
 * directly; resource residency, filtering and addressing remain owner state. */
typedef struct {uint32_t enabled,first_lod,last_lod;} RecompSamplerControl;
static inline int recomp_sampler_control_decode(uint32_t packed,RecompSamplerControl *out) {
    if(!out || (packed&~0x1ffffffu))return 0;
    *out=(RecompSamplerControl){packed>>24,packed&4095,(packed>>12)&4095};return 1;
}
static inline int recomp_sampler_control_pack(const RecompSamplerControl *v,uint32_t *out) {
    if(!v || !out || v->enabled>1 || v->first_lod>4095 || v->last_lod>4095)return 0;
    *out=(v->enabled<<24)|(v->last_lod<<12)|v->first_lod;return 1;
}
static inline int recomp_sampler_control_apply(RecompSamplerBinding *s,const RecompSamplerControl *v) {
    uint32_t packed;if(!recomp_sampler_binding_valid(s) || !recomp_sampler_control_pack(v,&packed))return 0;
    s->image_enabled=v->enabled;s->first_lod=(float)v->first_lod;s->last_lod=(float)v->last_lod;return 1;
}
#endif
