#ifndef RECOMP_VERTEX_OUTPUTS_H
#define RECOMP_VERTEX_OUTPUTS_H
#include <stdint.h>
#include <string.h>
#include <math.h>
/* Native post-vertex contract, before clipping/interpolation. Fog is already
 * a factor supplied by the native caller; this does NOT implement fog distance
 * conversion, fixed-function lighting or a console register interface. */
typedef struct {uint32_t secondary_enabled,secondary_alpha,fog_factor;} RecompVertexOutputs;
static inline int recomp_vertex_outputs_valid(const RecompVertexOutputs *p) {
    return p && p->secondary_enabled<=1 && p->secondary_alpha<=1 && p->fog_factor<=1;
}
static inline uint32_t recomp_vertex_outputs_uniform(const RecompVertexOutputs *p) {
    return recomp_vertex_outputs_valid(p)?8u|p->secondary_enabled|(p->secondary_alpha<<1)|(p->fog_factor<<2):0;
}
static inline float recomp_vertex_output_unit(float x) {
    if(isnan(x))return 1; if(x<=0)return 0; if(x>=1)return 1; return x;
}
static inline int recomp_vertex_outputs_apply(const RecompVertexOutputs *p,float diffuse[4],float secondary[4],float *fog) {
    if(!recomp_vertex_outputs_valid(p) || !diffuse || !secondary || !fog)return 0;
    RecompVertexOutputs copy=*p;p=&copy;
    uintptr_t a=(uintptr_t)diffuse,b=(uintptr_t)secondary,c=(uintptr_t)fog;
    if(a>UINTPTR_MAX-16 || b>UINTPTR_MAX-16 || c>UINTPTR_MAX-4 ||
       (a<b+16 && b<a+16) || (a<c+4 && c<a+16) || (b<c+4 && c<b+16))return 0;
    for(unsigned i=0;i<4;++i)diffuse[i]=recomp_vertex_output_unit(diffuse[i]);
    if(p->secondary_enabled){
        for(unsigned i=0;i<4;++i)secondary[i]=recomp_vertex_output_unit(secondary[i]);
        if(!p->secondary_alpha)secondary[3]=1;
    }else {secondary[0]=secondary[1]=secondary[2]=0;secondary[3]=1;}
    if(!p->fog_factor)*fog=1;
    return 1;
}
/* Partial native state updates. Fog is an already-computed factor selection;
 * secondary carries enable in bit0 and retained-alpha in bit1. */
typedef struct {RecompVertexOutputs value;uint32_t fields;} RecompVertexOutputState;
static inline int recomp_vertex_outputs_update(RecompVertexOutputState *state,unsigned kind,uint32_t value) {
    if(!state || kind>1 || value>(kind?3u:1u))return 0;
    if(kind){state->value.secondary_enabled=value&1;state->value.secondary_alpha=value>>1;state->fields|=2;}
    else {state->value.fog_factor=value;state->fields|=1;}
    return 1;
}
static inline int recomp_vertex_outputs_resolve(const RecompVertexOutputState *state,RecompVertexOutputs *out) {
    if(!state || !out || state->fields!=3 || !recomp_vertex_outputs_valid(&state->value))return 0;
    *out=state->value;return 1;
}
/* 0 HLSL, 1 GLSL. Policy values share one native shader variant. */
static inline const char *recomp_vertex_outputs_shader(unsigned glsl) {
#define RECOMP_OUTPUT_BODY(T,B) \
    "float recomp_output_unit(float x){if(isnan(x))return 1.0;if(x<=0.0)return 0.0;if(x>=1.0)return 1.0;return x;}\n" \
    "void recomp_outputs(float packed,inout " T " d,inout " T " s,inout float fog){uint bits=" B ";" \
    "if((bits&8u)==0u)return;d=" T "(recomp_output_unit(d.x),recomp_output_unit(d.y),recomp_output_unit(d.z),recomp_output_unit(d.w));" \
    "if((bits&1u)==0u)s=" T "(0.0,0.0,0.0,1.0);else {s=" T "(recomp_output_unit(s.x),recomp_output_unit(s.y),recomp_output_unit(s.z),recomp_output_unit(s.w));if((bits&2u)==0u)s.w=1.0;}if((bits&4u)==0u)fog=1.0;}\n"
    if(glsl>1)return NULL;
    return glsl?RECOMP_OUTPUT_BODY("vec4","uint(packed)"):RECOMP_OUTPUT_BODY("float4","(uint)packed");
#undef RECOMP_OUTPUT_BODY
}
#endif
