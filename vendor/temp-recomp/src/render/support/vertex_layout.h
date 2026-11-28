#ifndef RECOMP_VERTEX_LAYOUT_H
#define RECOMP_VERTEX_LAYOUT_H
#include <stdint.h>
/* Dense native float inputs ordered by shader location. Each enabled location
 * has 1..4 float32 components; GPU input fetch supplies missing (0,0,0,1).
 * No source GPU encodings, pointers, device objects or owned storage. */
typedef struct {
    uint32_t locations,components,stride,reserved;
} RecompVertexLayout;
static inline unsigned recomp_vertex_components(const RecompVertexLayout *v,unsigned location)
{return ((v->components>>(location*2))&3)+1;}
static inline int recomp_vertex_layout_valid(const RecompVertexLayout *v)
{
    if(!v || v->reserved || (v->locations&~0xffffu))return 0;
    uint32_t bytes=0,allowed=0;
    for(unsigned i=0;i<16;++i)if(v->locations&(1u<<i)) {
        allowed|=3u<<(i*2);bytes+=recomp_vertex_components(v,i)*4;
    }
    return !(v->components&~allowed) && v->stride==(bytes?bytes:16);
}
#endif
