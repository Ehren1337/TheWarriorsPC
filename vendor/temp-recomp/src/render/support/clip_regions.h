#ifndef RECOMP_CLIP_REGIONS_H
#define RECOMP_CLIP_REGIONS_H
#include <stdint.h>
/* Eight native half-open rectangles, their union or its complement. Empty
 * and inverted rectangles cover no pixels. No device/source enums or storage. */
typedef struct {uint16_t left,top,right,bottom;} RecompClipRect;
typedef struct {RecompClipRect rect[8];uint32_t enabled,exclusive;} RecompClipRegions;
static inline int recomp_clip_regions_valid(const RecompClipRegions *s)
{return s && s->enabled<=1 && s->exclusive<=1;}
static inline int recomp_clip_regions_pass(const RecompClipRegions *s,unsigned x,unsigned y)
{
    if(!s->enabled)return 1;
    for(unsigned i=0;i<8;++i){const RecompClipRect *r=&s->rect[i];
        if(x>=r->left && x<r->right && y>=r->top && y<r->bottom)return !s->exclusive;}
    return s->exclusive!=0;
}
static inline int recomp_clip_regions_complex(const RecompClipRegions *s)
{
    if(!s->enabled)return 0;if(s->exclusive)return 1;
    for(unsigned i=1;i<8;++i){const RecompClipRect *a=&s->rect[0],*b=&s->rect[i];
        if(a->left!=b->left || a->top!=b->top || a->right!=b->right || a->bottom!=b->bottom)return 1;}
    return 0;
}
/* Explicit suffix updates retain eight fixed rectangles. Mode and range
 * validation precede all writes; replication semantics belong to the caller. */
static inline int recomp_clip_regions_axis(RecompClipRegions *s,unsigned axis,unsigned first,unsigned count,uint16_t lo,uint16_t hi)
{
    if(!s || axis>1 || !count || first>=8 || count>8-first)return 0;
    for(unsigned i=first;i<first+count;++i){RecompClipRect *r=&s->rect[i];
        if(axis){r->top=lo;r->bottom=hi;}else {r->left=lo;r->right=hi;}}
    s->enabled=1;return 1;
}
#endif
