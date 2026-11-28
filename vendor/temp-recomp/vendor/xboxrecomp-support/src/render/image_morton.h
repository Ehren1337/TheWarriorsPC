#ifndef RECOMP_IMAGE_MORTON_H
#define RECOMP_IMAGE_MORTON_H
#include "image.h"
#include <stddef.h>
#include <string.h>
/* Borrowed power-of-two Morton storage. No source API/device enum, allocation,
 * cache or shader involvement. Conversion writes an existing BGRA upload. */
static inline int recomp_image_morton_valid(const RecompImageDesc *s) {
    return recomp_image_valid(s) && s->format<=RECOMP_IMAGE_RGBA8_UNORM &&
        s->width<=4096 && s->height<=4096 && !(s->width&(s->width-1)) &&
        !(s->height&(s->height-1)) && s->layers==1 && s->usage==RECOMP_IMAGE_GPU &&
        s->bindings==RECOMP_IMAGE_SAMPLE && !s->cpu_access;
}
static inline int recomp_image_morton_bgra(const RecompImageDesc *s,const void *data,size_t bytes,uint32_t *out,size_t words) {
    if(!data || !out || !recomp_image_morton_valid(s))return 0;
    size_t count=(size_t)s->width*s->height,extent=count*4;
    uintptr_t source=(uintptr_t)data,target=(uintptr_t)out;
    if(bytes<extent || words<count || source>UINTPTR_MAX-extent || target>UINTPTR_MAX-extent ||
       (source<target+extent && target<source+extent))return 0;
    uint32_t mx=0,my=0,position=1;
    for(uint32_t bit=1;bit<s->width || bit<s->height;bit<<=1) {
        if(bit<s->width){mx|=position;position<<=1;}
        if(bit<s->height){my|=position;position<<=1;}
    }
    const uint8_t *input=(const uint8_t *)data;uint32_t row=0;
    for(uint32_t y=0;y<s->height;++y) {
        uint32_t column=0;
        for(uint32_t x=0;x<s->width;++x) {
            uint32_t color;memcpy(&color,input+(size_t)(column|row)*4,4);
            if(s->format==RECOMP_IMAGE_RGBA8_UNORM)color=(color&0xff00ff00u)|((color&255)<<16)|((color>>16)&255);
            else if(s->format==RECOMP_IMAGE_BGRX8_UNORM)color|=0xff000000u;
            out[(size_t)y*s->width+x]=color;column=(column-mx)&mx;
        }
        row=(row-my)&my;
    }
    return 1;
}
#endif
