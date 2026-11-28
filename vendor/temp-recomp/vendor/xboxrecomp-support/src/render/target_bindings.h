#ifndef RECOMP_TARGET_BINDINGS_H
#define RECOMP_TARGET_BINDINGS_H
#include <stdint.h>
#include <string.h>
/* Native render-buffer offsets and row pitches. Buffer origins/ownership belong
 * to the renderer context. No console words, allocation or retained pointers. */
typedef struct {uint32_t color_pitch,depth_pitch,color_offset,depth_offset;} RecompTargetBindings;
typedef struct {
    int (*service)(void *); /* Optional CPU-view service; before/after each bind. */
    int (*bind)(void *,unsigned,const RecompTargetBindings *); /* 0 pitches,1 color,2 depth */
    int (*order)(void *);
} RecompTargetBindingOps;
static inline int recomp_target_bindings_valid(const RecompTargetBindings *s) {
    return s && s->color_pitch<=65535 && s->depth_pitch<=65535;
}
/* Validate/snapshot before callbacks; preserve all three boundaries. A callback
 * failure retains the executed prefix; this is NOT a GPU rollback transaction. */
static inline int recomp_target_bindings_apply(const RecompTargetBindings *s,const RecompTargetBindingOps *ops,void *context) {
    if(!s || !ops || !ops->bind || !ops->order)return 0;
    RecompTargetBindings copy;memcpy(&copy,s,sizeof(copy));
    if(!recomp_target_bindings_valid(&copy))return 0;
    for(unsigned phase=0;phase<3;++phase) {
        if(ops->service && !ops->service(context))return 0;
        if(!ops->bind(context,phase,&copy))return 0;
        if(ops->service && !ops->service(context))return 0;
        if(!ops->order(context))return 0;
    }
    return 1;
}
#endif
