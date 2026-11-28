#ifndef RECOMP_CLEAR_STATE_H
#define RECOMP_CLEAR_STATE_H
#include <stdint.h>
#include <math.h>
#include "clip_regions.h"
/* Native half-open clear region; empty/unrepresentable source regions retain
 * the source path. This is borrowed state, with no image or GPU allocation. */
static inline int recomp_clear_rect_unpack(uint32_t horizontal,uint32_t vertical,RecompClipRect *out) {
    RecompClipRect next={(uint16_t)horizontal,(uint16_t)vertical,(uint16_t)(horizontal>>16),(uint16_t)(vertical>>16)};
    if(!out || next.left>=next.right || next.top>=next.bottom)return 0;
    *out=next;return 1;
}
/* RGBA8 is numeric RRGGBBAA. Attachments are R/G/B/A/depth/stencil bits.
 * Values describe both supported depth encodings without choosing a surface. */
typedef struct {uint32_t rgba8;float depth16,depth24;uint32_t stencil;} RecompClearValues;
typedef struct {uint32_t rgba8,attachments;float depth;uint32_t stencil;} RecompClearState;
static inline int recomp_clear_state_valid(const RecompClearState *s) {
    return s && s->attachments<=63 && isfinite(s->depth) && s->depth>=0 && s->depth<=1 && s->stencil<=255;
}
static inline RecompClearState recomp_clear_state(const RecompClearValues *v,unsigned attachments,unsigned depth_bytes) {
    return (RecompClearState){v->rgba8,attachments,depth_bytes==2?v->depth16:v->depth24,v->stencil};
}
#endif
