#ifndef RECOMP_RENDER_STATE_H
#define RECOMP_RENDER_STATE_H
#include <stdint.h>

/* Native renderer vocabulary. Source GPU values and guest addresses belong
 * in adapters, never in these descriptors. Zero initialization is valid.
 * Version 1 has a fixed eight-byte raster descriptor and no owned storage. */
#define RECOMP_RENDER_STATE_VERSION 1u
enum RecompCullMode {
    RECOMP_CULL_NONE=0, RECOMP_CULL_FRONT=1,
    RECOMP_CULL_BACK=2, RECOMP_CULL_BOTH=3
};
enum RecompFrontFace { RECOMP_FRONT_CW=0, RECOMP_FRONT_CCW=1 };
typedef struct {
    uint32_t cull_mode,front_face;
} RecompRasterState;
static inline int recomp_raster_valid(const RecompRasterState *state)
{
    return state && state->cull_mode<=RECOMP_CULL_BOTH && state->front_face<=RECOMP_FRONT_CCW;
}
/* Device-independent depth/stencil state. No source GPU values or ownership.
 * Zero initialization disables tests and selects KEEP for stencil operations.
 * depth_enabled accepts any nonzero boolean bit pattern, retaining source BOOL
 * bits for exact API descriptor parity. Other enable/write flags are 0 or 1. */
enum RecompCompare {
    RECOMP_COMPARE_NEVER=0, RECOMP_COMPARE_LESS, RECOMP_COMPARE_EQUAL,
    RECOMP_COMPARE_LESS_EQUAL, RECOMP_COMPARE_GREATER, RECOMP_COMPARE_NOT_EQUAL,
    RECOMP_COMPARE_GREATER_EQUAL, RECOMP_COMPARE_ALWAYS
};
enum RecompStencilOp {
    RECOMP_STENCIL_KEEP=0, RECOMP_STENCIL_ZERO, RECOMP_STENCIL_REPLACE,
    RECOMP_STENCIL_INCREMENT_CLAMP, RECOMP_STENCIL_DECREMENT_CLAMP,
    RECOMP_STENCIL_INVERT, RECOMP_STENCIL_INCREMENT_WRAP, RECOMP_STENCIL_DECREMENT_WRAP
};
typedef struct {
    uint32_t depth_enabled,depth_write,depth_compare;
    uint32_t stencil_enabled,stencil_compare,stencil_reference;
    uint32_t stencil_read_mask,stencil_write_mask;
    uint32_t stencil_fail,stencil_depth_fail,stencil_pass;
} RecompDepthStencilState;
static inline int recomp_depth_stencil_valid(const RecompDepthStencilState *s)
{
    return s && s->depth_write<=1 && s->stencil_enabled<=1 &&
        s->depth_compare<=RECOMP_COMPARE_ALWAYS && s->stencil_compare<=RECOMP_COMPARE_ALWAYS &&
        s->stencil_read_mask<=255 && s->stencil_write_mask<=255 &&
        s->stencil_fail<=RECOMP_STENCIL_DECREMENT_WRAP &&
        s->stencil_depth_fail<=RECOMP_STENCIL_DECREMENT_WRAP && s->stencil_pass<=RECOMP_STENCIL_DECREMENT_WRAP;
}

/* Native blend factors and RGBA lane mask. No source enums or owned storage.
 * enabled retains nonzero BOOL semantics; all other fields are canonical.
 * Zero initialization disables blending and color writes. */
enum RecompBlendFactor {
    RECOMP_BLEND_ZERO=0,RECOMP_BLEND_ONE,RECOMP_BLEND_SRC_COLOR,RECOMP_BLEND_INV_SRC_COLOR,
    RECOMP_BLEND_SRC_ALPHA,RECOMP_BLEND_INV_SRC_ALPHA,RECOMP_BLEND_DST_ALPHA,
    RECOMP_BLEND_INV_DST_ALPHA,RECOMP_BLEND_DST_COLOR,RECOMP_BLEND_INV_DST_COLOR,
    RECOMP_BLEND_SRC_ALPHA_SATURATE,RECOMP_BLEND_CONSTANT,RECOMP_BLEND_INV_CONSTANT
};
enum RecompBlendOp {RECOMP_BLEND_ADD=0,RECOMP_BLEND_SUBTRACT,RECOMP_BLEND_REVERSE_SUBTRACT,RECOMP_BLEND_MIN,RECOMP_BLEND_MAX};
typedef struct {
    uint32_t enabled,src_color,dst_color,src_alpha,dst_alpha;
    uint32_t color_op,alpha_op,write_mask;
    float constant[4];
} RecompBlendState;
static inline int recomp_blend_alpha_factor_valid(uint32_t f)
{
    return f==RECOMP_BLEND_ZERO || f==RECOMP_BLEND_ONE ||
        (f>=RECOMP_BLEND_SRC_ALPHA && f<=RECOMP_BLEND_INV_DST_ALPHA) ||
        f==RECOMP_BLEND_CONSTANT || f==RECOMP_BLEND_INV_CONSTANT;
}
static inline int recomp_blend_valid(const RecompBlendState *s)
{
    if(!s || s->src_color>RECOMP_BLEND_INV_CONSTANT || s->dst_color>RECOMP_BLEND_INV_CONSTANT ||
       !recomp_blend_alpha_factor_valid(s->src_alpha) || !recomp_blend_alpha_factor_valid(s->dst_alpha) ||
       s->color_op>RECOMP_BLEND_MAX || s->alpha_op>RECOMP_BLEND_MAX || s->write_mask>15)return 0;
    /* Comparisons also reject NaN/Infinity without OS-specific headers. */
    for(unsigned i=0;i<4;++i)if(!(s->constant[i]>=0 && s->constant[i]<=1))return 0;
    return 1;
}

/* Rounded byte-alpha test. UINT reference preserves compatibility thresholds
 * above 255; enabled uses nonzero boolean semantics. No owned storage. */
typedef struct {uint32_t enabled,compare,reference;} RecompAlphaTestState;
static inline int recomp_alpha_test_valid(const RecompAlphaTestState *s)
{ return s && s->compare<=RECOMP_COMPARE_ALWAYS; }

/* Native texture sampling only: no artwork, image storage or ownership.
 * Zero is point filtering/wrap at LOD 0. Device API validates bias range.
 * LOD bounds must be ordered and non-NaN; native producers may use infinity. */
enum RecompTextureAddress {RECOMP_ADDRESS_WRAP=0,RECOMP_ADDRESS_MIRROR,RECOMP_ADDRESS_CLAMP};
enum RecompTextureFilter {RECOMP_FILTER_POINT=0,RECOMP_FILTER_LINEAR};
typedef struct {
    uint32_t address_u,address_v,address_w,min_filter,mag_filter,mip_filter;
    float min_lod,max_lod,lod_bias;
} RecompSamplerState;
static inline int recomp_sampler_valid(const RecompSamplerState *s)
{
    return s && s->address_u<=RECOMP_ADDRESS_CLAMP && s->address_v<=RECOMP_ADDRESS_CLAMP &&
        s->address_w<=RECOMP_ADDRESS_CLAMP && s->min_filter<=RECOMP_FILTER_LINEAR &&
        s->mag_filter<=RECOMP_FILTER_LINEAR && s->mip_filter<=RECOMP_FILTER_LINEAR && s->min_lod<=s->max_lod;
}

#endif
