#ifndef RECOMP_DEPTH_BINDING_H
#define RECOMP_DEPTH_BINDING_H
#include "render_state.h"
enum RecompDepthBindingKind {RECOMP_DEPTH_ENABLE=1,RECOMP_DEPTH_COMPARE,RECOMP_DEPTH_WRITE,RECOMP_STENCIL_ENABLE,RECOMP_STENCIL_COMPARE,RECOMP_STENCIL_REFERENCE,RECOMP_STENCIL_READ_MASK,RECOMP_STENCIL_WRITE_MASK,RECOMP_STENCIL_FAIL,RECOMP_STENCIL_DEPTH_FAIL,RECOMP_STENCIL_PASS,RECOMP_DEPTH_CONTROL_FLAGS};
enum RecompDepthControlFlags {RECOMP_DEPTH_STENCIL_WRITE=1,RECOMP_DEPTH_FLOAT_ENCODING=2,RECOMP_DEPTH_RECIPROCAL=4,RECOMP_DEPTH_PERSPECTIVE=8};
typedef struct {RecompDepthStencilState state;uint32_t control_flags;} RecompDepthBinding;
static inline int recomp_depth_binding_value_valid(uint32_t kind,uint32_t value) {
    switch(kind) {
    case RECOMP_DEPTH_ENABLE:case RECOMP_DEPTH_WRITE:case RECOMP_STENCIL_ENABLE:return 1;
    case RECOMP_DEPTH_CONTROL_FLAGS:return value<=15;
    case RECOMP_DEPTH_COMPARE:case RECOMP_STENCIL_COMPARE:return value<=RECOMP_COMPARE_ALWAYS;
    case RECOMP_STENCIL_REFERENCE:case RECOMP_STENCIL_READ_MASK:case RECOMP_STENCIL_WRITE_MASK:return value<=255;
    case RECOMP_STENCIL_FAIL:case RECOMP_STENCIL_DEPTH_FAIL:case RECOMP_STENCIL_PASS:return value<=RECOMP_STENCIL_DECREMENT_WRAP;
    default:return 0;
    }
}
static inline int recomp_depth_binding_write(RecompDepthBinding *b,uint32_t kind,uint32_t value) {
    if(!b || !recomp_depth_binding_value_valid(kind,value))return 0;
    switch(kind) {
    case RECOMP_DEPTH_CONTROL_FLAGS:b->control_flags=value;break;
    case RECOMP_DEPTH_ENABLE:b->state.depth_enabled=value;break;
    case RECOMP_DEPTH_COMPARE:b->state.depth_compare=value;break;
    case RECOMP_DEPTH_WRITE:b->state.depth_write=value!=0;break;
    case RECOMP_STENCIL_ENABLE:b->state.stencil_enabled=value!=0;break;
    case RECOMP_STENCIL_COMPARE:b->state.stencil_compare=value;break;
    case RECOMP_STENCIL_REFERENCE:b->state.stencil_reference=value;break;
    case RECOMP_STENCIL_READ_MASK:b->state.stencil_read_mask=value;break;
    case RECOMP_STENCIL_WRITE_MASK:b->state.stencil_write_mask=value;break;
    case RECOMP_STENCIL_FAIL:b->state.stencil_fail=value;break;
    case RECOMP_STENCIL_DEPTH_FAIL:b->state.stencil_depth_fail=value;break;
    case RECOMP_STENCIL_PASS:b->state.stencil_pass=value;break;
    }return 1;
}
static inline int recomp_depth_binding_resolve(const RecompDepthBinding *b,uint32_t depth_bytes,RecompDepthStencilState *out) {
    if(!b || !out || b->control_flags>15)return 0;RecompDepthStencilState s=b->state;
    s.depth_write=s.depth_write!=0;s.stencil_enabled=s.stencil_enabled!=0 && depth_bytes==4;
    if(!s.depth_enabled)s.depth_compare=RECOMP_COMPARE_ALWAYS;
    if(!s.stencil_enabled){s.stencil_compare=RECOMP_COMPARE_ALWAYS;s.stencil_fail=s.stencil_depth_fail=s.stencil_pass=RECOMP_STENCIL_KEEP;}
    if(!(b->control_flags&RECOMP_DEPTH_STENCIL_WRITE))s.stencil_write_mask=0;
    if(!recomp_depth_stencil_valid(&s))return 0;*out=s;return 1;
}
#endif
