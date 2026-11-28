#ifndef RECOMP_IMAGE_H
#define RECOMP_IMAGE_H
#include <stdint.h>
/* Native image resource vocabulary. No guest addresses, content or ownership.
 * Explicit dimensions/mips/layers are required. One sample per array layer;
 * source antialiasing reconstruction remains in its adapter. */
enum RecompImageFormat {
    RECOMP_IMAGE_BGRA8_UNORM=0,RECOMP_IMAGE_BGRX8_UNORM,RECOMP_IMAGE_RGBA8_UNORM,
    RECOMP_IMAGE_BC1_UNORM,RECOMP_IMAGE_BC2_UNORM,RECOMP_IMAGE_BC3_UNORM,
    RECOMP_IMAGE_D16_TYPELESS,RECOMP_IMAGE_D24S8_TYPELESS
};
enum RecompImageUsage {RECOMP_IMAGE_GPU=0,RECOMP_IMAGE_STAGING};
enum RecompImageBinding {RECOMP_IMAGE_SAMPLE=1,RECOMP_IMAGE_COLOR=2,RECOMP_IMAGE_DEPTH=4,RECOMP_IMAGE_STORAGE=8};
enum RecompImageCpuAccess {RECOMP_IMAGE_READ=1,RECOMP_IMAGE_WRITE=2};
typedef struct {uint32_t width,height,levels,layers,format,usage,bindings,cpu_access;} RecompImageDesc;
static inline int recomp_image_valid(const RecompImageDesc *s)
{
    if(!s || !s->width || !s->height || !s->levels || s->levels>16 || !s->layers ||
       s->format>RECOMP_IMAGE_D24S8_TYPELESS || s->usage>RECOMP_IMAGE_STAGING || s->bindings>15 || s->cpu_access>3)return 0;
    uint32_t edge=s->width>s->height?s->width:s->height,mips=1;
    while(edge>1){edge/=2;++mips;}if(s->levels>mips)return 0;
    if(s->usage==RECOMP_IMAGE_STAGING){if(s->bindings || !s->cpu_access)return 0;}
    else if(s->cpu_access)return 0;
    if(s->format>=RECOMP_IMAGE_D16_TYPELESS) {
        if(s->bindings & (RECOMP_IMAGE_COLOR|RECOMP_IMAGE_STORAGE))return 0;
    } else if(s->bindings & RECOMP_IMAGE_DEPTH)return 0;
    if(s->format>=RECOMP_IMAGE_BC1_UNORM && s->format<=RECOMP_IMAGE_BC3_UNORM &&
       ((s->width%4) || (s->height%4) || (s->bindings & ~RECOMP_IMAGE_SAMPLE)))return 0;
    if((s->bindings & RECOMP_IMAGE_STORAGE) && s->format!=RECOMP_IMAGE_RGBA8_UNORM)return 0;
    return 1;
}
#endif
