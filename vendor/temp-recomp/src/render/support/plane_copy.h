#ifndef RECOMP_PLANE_COPY_H
#define RECOMP_PLANE_COPY_H
#include <stdint.h>
#include <string.h>
/* Native full-view point copy. The owner supplies a distinct source array
 * plane and destination plane zero. No guest formats, addresses or storage. */
typedef struct {
    uint32_t width,height,count,source_layer,opaque_alpha;
    float xy[6][2];
} RecompPlaneCopy;
static inline int recomp_plane_copy_valid(const RecompPlaneCopy *s)
{
    if(!s || !s->width || !s->height || s->width>4096 || s->height>4096 ||
       (s->count!=3 && s->count!=6) || !s->source_layer || s->source_layer>3 || s->opaque_alpha>1)return 0;
    unsigned missing[2]={0},scale=0;
    for(unsigned triangle=0;triangle<s->count/3;++triangle) {
        unsigned corners=0;
        for(unsigned j=0;j<3;++j) {
            const float *p=s->xy[triangle*3+j];unsigned x=0,y=0,k=0;
            if(p[0]==(float)s->width)x=1,k=1;
            else if(p[0]==4.0f*s->width)x=1,k=4;
            else if(p[0]!=0)return 0;
            if(p[1]==(float)s->height)y=1,k=k?k:1;
            else if(p[1]==4.0f*s->height)y=1,k=k?k:4;
            else if(p[1]!=0)return 0;
            if(k && scale && k!=scale)return 0;
            if(k)scale=k;
            if((x && p[0]!=(float)(scale*s->width)) || (y && p[1]!=(float)(scale*s->height)))return 0;
            unsigned bit=1u<<(x+2*y);if(corners&bit)return 0;corners|=bit;
        }
        for(unsigned j=0;j<4;++j)if(!(corners&(1u<<j)))missing[triangle]=j;
    }
    /* Oversized origin triangle covers every pixel center; paired rectangle
     * triangles have opposite missing corners and cover one complete view. */
    return s->count==3 ? scale==4 && missing[0]==3 : (missing[0]^missing[1])==3;
}
/* Publish one borrowed BGRA row from a completed snapshot. No allocation,
 * overlap, padding writes or device/source encoding; opaque alpha is exact. */
static inline int recomp_plane_copy_row32(void *destination,const void *source,unsigned count,unsigned opaque_alpha)
{
    if(opaque_alpha>1 || count>4096 || (count && (!destination || !source)))return 0;
    if(!count)return 1;
    uintptr_t a=(uintptr_t)destination,b=(uintptr_t)source;size_t bytes=(size_t)count*4;
    if(a>UINTPTR_MAX-bytes || b>UINTPTR_MAX-bytes ||
       (a<=b ? b-a<bytes : a-b<bytes))return 0;
    if(!opaque_alpha){memcpy(destination,source,bytes);return 1;}
    for(unsigned i=0;i<count;++i){uint32_t value;memcpy(&value,(const uint8_t *)source+i*4,4);
        value|=0xff000000u;memcpy((uint8_t *)destination+i*4,&value,4);}
    return 1;
}
/* Exact borrowed-row comparison for a GPU alias of a completed snapshot.
 * CPU rows may be packed or interleaved; alpha policy belongs to the owner. */
static inline int recomp_plane_copy_match32(const void *cpu,unsigned stride,const void *source,unsigned count,unsigned opaque_alpha)
{
    if((stride!=4 && stride!=8) || opaque_alpha>1 || count>4096 ||
       (count && (!cpu || !source)))return 0;
    if(!count)return 1;
    if((uintptr_t)cpu>UINTPTR_MAX-((size_t)(count-1)*stride+4) ||
       (uintptr_t)source>UINTPTR_MAX-(size_t)count*4)return 0;
    for(unsigned i=0;i<count;++i){uint32_t expected,actual;
        memcpy(&expected,(const uint8_t *)source+i*4,4);memcpy(&actual,(const uint8_t *)cpu+(size_t)i*stride,4);
        if(opaque_alpha)expected|=0xff000000u;if(actual!=expected)return 0;}
    return 1;
}
static const char recomp_plane_copy_vs[]=
 "cbuffer C:register(b0){float4 position[6];float4 size;}"
 "float4 main(uint i:SV_VertexID):SV_Position{return float4(position[i].x/size.x*2-1,1-position[i].y/size.y*2,.5,1);}";
static const char recomp_plane_copy_ps[]=
 "cbuffer C:register(b0){float4 position[6];float4 size;}Texture2DArray<float4> image:register(t0);"
 "float4 main(float4 p:SV_Position):SV_Target{float4 c=image.Load(int4(int2(p.xy),0,0));return float4(c.rgb,size.z!=0?1:c.a);}";
#endif
