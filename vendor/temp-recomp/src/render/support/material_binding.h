#ifndef RECOMP_MATERIAL_BINDING_H
#define RECOMP_MATERIAL_BINDING_H
/* Native material ABI v2 (source callers must rebuild). Immutable program is an owned-generation identity;
 * the caller holds a reference and all borrowed uniforms through submission.
 * Constants are 18 float4 values, fog_color is four floats. No device types,
 * source register encodings, source objects or uniform ownership live here. */
#include <stdint.h>
#include "bump2d.h"
/* A dependent sample reads an earlier native stage. Channel selectors are RGBA
 * indices, not device swizzles. SIGNED8_UNORM interprets an unsigned normalized
 * byte channel as two's-complement displacement divided by 127; values are not
 * clamped (byte 128 maps below -1). FLOAT uses the supplied channel directly.
 * Four borrowed rows remain immutable through the draw call, then are consumed.
 */
enum RecompDisplacementEncoding {RECOMP_DISPLACEMENT_FLOAT,RECOMP_DISPLACEMENT_SIGNED8_UNORM};
typedef struct {
    RecompBump2D transform;
    uint8_t source_stage,channel_u,channel_v,channel_luminance;
    uint32_t encoding;
} RecompDependentSample;
static inline int recomp_dependent_sample_valid(const RecompDependentSample *sample,unsigned stage,int luminance){
    return sample && stage>0 && stage<4 && sample->source_stage<stage &&
        sample->channel_u<4 && sample->channel_v<4 && sample->channel_luminance<4 &&
        sample->encoding<=RECOMP_DISPLACEMENT_SIGNED8_UNORM && recomp_bump2d_valid(&sample->transform,luminance);
}
/* NONE supplies opaque black (0,0,0,1), regardless of any bound resource.
 * SAMPLE and VARYING supply their actual four-component input. */
enum RecompMaterialTextureMode {
    RECOMP_MATERIAL_TEXTURE_NONE,RECOMP_MATERIAL_TEXTURE_SAMPLE,
    RECOMP_MATERIAL_TEXTURE_VARYING,RECOMP_MATERIAL_TEXTURE_BUMP,RECOMP_MATERIAL_TEXTURE_BUMP_LUMINANCE
};
/* Compact ordinary four-stage selection. Dependent modes require explicit
 * borrowed rows through RecompMaterialBinding, not this parameter-free record. */
static inline int recomp_material_modes_unpack(uint32_t packed,uint8_t modes[4]) {
    uint8_t next[4];if(!modes)return 0;
    for(unsigned i=0;i<4;++i){next[i]=(uint8_t)(packed>>(i*8));if(next[i]>RECOMP_MATERIAL_TEXTURE_VARYING)return 0;}
    for(unsigned i=0;i<4;++i)modes[i]=next[i];return 1;
}
typedef struct {
    uint64_t program;
    const float *constants,*fog_color;
    uint8_t texture_mode[4];
    const RecompDependentSample *dependent; /* Four borrowed rows; NULL for ordinary modes. */
} RecompMaterialBinding;
static inline int recomp_material_binding_valid(const RecompMaterialBinding *binding){
    if(!binding || !binding->program || !binding->constants || !binding->fog_color)return 0;
    for(unsigned i=0;i<4;++i){
        unsigned mode=binding->texture_mode[i];
        if(mode>RECOMP_MATERIAL_TEXTURE_BUMP_LUMINANCE)return 0;
        if(mode>=RECOMP_MATERIAL_TEXTURE_BUMP && (!binding->dependent ||
            !recomp_dependent_sample_valid(binding->dependent+i,i,mode==RECOMP_MATERIAL_TEXTURE_BUMP_LUMINANCE)))return 0;
    }
    return 1;
}
#endif
