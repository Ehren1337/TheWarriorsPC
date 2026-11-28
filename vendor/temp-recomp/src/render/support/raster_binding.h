#ifndef RECOMP_RASTER_BINDING_H
#define RECOMP_RASTER_BINDING_H
#include "render_state.h"
/* Persistent native state: disabling culling preserves the selected face.
 * Zero initialization is valid. No source GPU constants, owners or allocation. */
enum RecompRasterKind {
    RECOMP_RASTER_ENABLE=1,RECOMP_RASTER_FACE,RECOMP_RASTER_FRONT,
    RECOMP_RASTER_FLAT,RECOMP_RASTER_PROVOKING_FIRST
};
typedef struct {
    uint32_t enabled,face,front,flat,provoking_first;
} RecompRasterBinding;
static inline int recomp_raster_value_valid(uint32_t kind,uint32_t value) {
    switch(kind) {
    case RECOMP_RASTER_FACE:return value<=RECOMP_CULL_BOTH;
    case RECOMP_RASTER_ENABLE:case RECOMP_RASTER_FRONT:
    case RECOMP_RASTER_FLAT:case RECOMP_RASTER_PROVOKING_FIRST:return value<=1;
    default:return 0;
    }
}
static inline int recomp_raster_binding_write(RecompRasterBinding *s,uint32_t kind,uint32_t value) {
    if(!s || !recomp_raster_value_valid(kind,value))return 0;
    switch(kind) {
    case RECOMP_RASTER_ENABLE:s->enabled=value;break;
    case RECOMP_RASTER_FACE:s->face=value;break;
    case RECOMP_RASTER_FRONT:s->front=value;break;
    case RECOMP_RASTER_FLAT:s->flat=value;break;
    case RECOMP_RASTER_PROVOKING_FIRST:s->provoking_first=value;break;
    }return 1;
}
static inline int recomp_raster_binding_resolve(const RecompRasterBinding *s,RecompRasterState *out) {
    if(!s || !out || s->enabled>1 || s->face>RECOMP_CULL_BOTH || s->front>1 ||
       s->flat>1 || s->provoking_first>1)return 0;
    RecompRasterState state={s->enabled?s->face:RECOMP_CULL_NONE,s->front};
    *out=state;return 1;
}
#endif
