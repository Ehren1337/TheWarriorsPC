#ifndef RECOMP_PIXEL_BINDING_H
#define RECOMP_PIXEL_BINDING_H
#include "render_state.h"
/* Native delayed pixel state. Constant-alpha factors are distinguished until
 * resolution; mixed RGB/alpha constants retain explicit rejection. */
enum RecompPixelKind {RECOMP_PIXEL_ALPHA_ENABLE=1,RECOMP_PIXEL_ALPHA_COMPARE,RECOMP_PIXEL_ALPHA_REFERENCE,RECOMP_PIXEL_BLEND_ENABLE,RECOMP_PIXEL_BLEND_SOURCE,RECOMP_PIXEL_BLEND_DESTINATION,RECOMP_PIXEL_BLEND_CONSTANT,RECOMP_PIXEL_BLEND_OPERATION,RECOMP_PIXEL_WRITE_MASK};
enum RecompBindingBlendFactor {RECOMP_BIND_CONSTANT_ALPHA=13,RECOMP_BIND_INV_CONSTANT_ALPHA=14};
typedef struct {RecompAlphaTestState alpha;uint32_t blend_enabled,source,destination,operation,rgba8,write_mask;} RecompPixelBinding;
static inline int recomp_pixel_value_valid(uint32_t kind,uint32_t value) {
    switch(kind) {
    case RECOMP_PIXEL_ALPHA_ENABLE:case RECOMP_PIXEL_ALPHA_REFERENCE:case RECOMP_PIXEL_BLEND_ENABLE:case RECOMP_PIXEL_BLEND_CONSTANT:return 1;
    case RECOMP_PIXEL_ALPHA_COMPARE:return value<=RECOMP_COMPARE_ALWAYS;
    case RECOMP_PIXEL_BLEND_SOURCE:case RECOMP_PIXEL_BLEND_DESTINATION:return value<=RECOMP_BIND_INV_CONSTANT_ALPHA;
    case RECOMP_PIXEL_BLEND_OPERATION:return value<=RECOMP_BLEND_MAX;
    case RECOMP_PIXEL_WRITE_MASK:return value<=15;
    default:return 0;
    }
}
static inline int recomp_pixel_binding_write(RecompPixelBinding *s,uint32_t kind,uint32_t value) {
    if(!s || !recomp_pixel_value_valid(kind,value))return 0;
    switch(kind) {
    case RECOMP_PIXEL_ALPHA_ENABLE:s->alpha.enabled=value;break;
    case RECOMP_PIXEL_ALPHA_COMPARE:s->alpha.compare=value;break;
    case RECOMP_PIXEL_ALPHA_REFERENCE:s->alpha.reference=value;break;
    case RECOMP_PIXEL_BLEND_ENABLE:s->blend_enabled=value;break;
    case RECOMP_PIXEL_BLEND_SOURCE:s->source=value;break;
    case RECOMP_PIXEL_BLEND_DESTINATION:s->destination=value;break;
    case RECOMP_PIXEL_BLEND_CONSTANT:s->rgba8=value;break;
    case RECOMP_PIXEL_BLEND_OPERATION:s->operation=value;break;
    case RECOMP_PIXEL_WRITE_MASK:s->write_mask=value;break;
    }return 1;
}
static inline int recomp_pixel_binding_resolve(const RecompPixelBinding *s,RecompBlendState *blend,RecompAlphaTestState *alpha) {
    if(!s || !blend || !alpha || s->operation>RECOMP_BLEND_MAX || s->write_mask>15)return 0;
    RecompAlphaTestState a=s->alpha;if(!a.enabled)a.compare=RECOMP_COMPARE_ALWAYS;
    if(!recomp_alpha_test_valid(&a))return 0;
    int use_alpha=s->source==RECOMP_BIND_CONSTANT_ALPHA || s->source==RECOMP_BIND_INV_CONSTANT_ALPHA || s->destination==RECOMP_BIND_CONSTANT_ALPHA || s->destination==RECOMP_BIND_INV_CONSTANT_ALPHA;
    if(use_alpha && (s->source==RECOMP_BLEND_CONSTANT || s->source==RECOMP_BLEND_INV_CONSTANT || s->destination==RECOMP_BLEND_CONSTANT || s->destination==RECOMP_BLEND_INV_CONSTANT))return 0;
    RecompBlendState b={0};b.enabled=s->blend_enabled;b.color_op=b.alpha_op=s->operation;b.write_mask=s->write_mask;
    if(b.enabled) {
        if(s->source>14 || s->destination>14)return 0;
        static const uint32_t factors[15]={0,1,4,5,4,5,6,7,6,7,1,11,12,11,12};
        b.src_color=s->source>=13?s->source-2:s->source;b.dst_color=s->destination>=13?s->destination-2:s->destination;
        b.src_alpha=factors[s->source];b.dst_alpha=factors[s->destination];
    }else {b.src_color=b.src_alpha=RECOMP_BLEND_ONE;b.dst_color=b.dst_alpha=RECOMP_BLEND_ZERO;}
    for(unsigned i=0;i<4;++i)b.constant[i]=(float)((s->rgba8>>(i*8))&255)/255.0f;
    if(use_alpha)b.constant[0]=b.constant[1]=b.constant[2]=b.constant[3];
    *blend=b;*alpha=a;return 1;
}
#endif
