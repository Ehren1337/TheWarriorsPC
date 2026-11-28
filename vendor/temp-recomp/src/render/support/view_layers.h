#ifndef RECOMP_VIEW_LAYERS_H
#define RECOMP_VIEW_LAYERS_H
#include <stdint.h>
#include <math.h>
/* Native per-instance views, common scissor. Caller binds array targets and
 * shaders that route each instance to corresponding target/viewport indices.
 * No source sample/control fields, resource ownership or persistent storage. */
typedef struct {float left,top,width,height,min_depth,max_depth;} RecompViewLayer;
typedef struct {uint32_t count;RecompViewLayer views[4];int32_t left,top,right,bottom;} RecompViewLayers;
static inline int recomp_view_layers_valid(const RecompViewLayers *v) {
    if(!v || !v->count || v->count>4 || v->left>v->right || v->top>v->bottom)return 0;
    for(unsigned i=0;i<v->count;++i) {
        const RecompViewLayer *p=&v->views[i];
        if(!isfinite(p->left) || !isfinite(p->top) || !isfinite(p->width) || !isfinite(p->height) ||
           !(p->width>0) || !(p->height>0) || !(p->min_depth>=0) || !(p->max_depth<=1) || !(p->min_depth<=p->max_depth))return 0;
    }
    return 1;
}
#endif
