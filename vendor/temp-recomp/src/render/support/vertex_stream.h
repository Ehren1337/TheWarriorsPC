#ifndef RECOMP_VERTEX_STREAM_H
#define RECOMP_VERTEX_STREAM_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include "vertex_layout.h"
/* Borrowed native byte views. The serialized caller owns readable input and
 * output storage for this call. Views must not overlap output. No allocation,
 * persistent pointer identity, source commands, or graphics API dependency. */
enum RecompVertexFormat {
    RECOMP_VERTEX_FLOAT32, RECOMP_VERTEX_RGBA8_UNORM,
    RECOMP_VERTEX_BGRA8_UNORM, RECOMP_VERTEX_SNORM_11_11_10,
    RECOMP_VERTEX_CONSTANT_FLOAT4
};
typedef struct {
    const void *data;
    size_t bytes;
    uint32_t stride,format,components;
} RecompVertexView;
/* Native interleaved element storage: padded_bytes includes row padding.
 * Zero components/bytes means a constant float4 at that input location.
 * Ordered by native input location, with no source register encoding. */
typedef struct {uint32_t format,components,padded_bytes;} RecompVertexElement;
/* Compact native stream format: low nibble is native scalar format;
 * next nibble is stored element count (including padding beyond shader width),
 * byte 1 is byte stride. Upper half is opaque mirror metadata, not layout math.
 * Reserved scalar formats retain a footprint but reject native gathering. */
static inline RecompVertexElement recomp_vertex_stream_element(uint32_t word)
{
    unsigned kind=word&15,stored=(word>>4)&15;
    RecompVertexElement e={0,0,0};
    if(!stored)return e;
    e.components=stored<4?stored:4;
    if(kind==RECOMP_VERTEX_FLOAT32){e.format=kind;e.padded_bytes=stored*4;}
    else if(kind==RECOMP_VERTEX_RGBA8_UNORM){e.format=kind;e.padded_bytes=(stored+3)&~3u;}
    else if(kind==RECOMP_VERTEX_BGRA8_UNORM){e.format=kind;e.components=4;e.padded_bytes=4;}
    else if(kind==RECOMP_VERTEX_SNORM_11_11_10){e.format=kind;e.components=3;e.padded_bytes=stored*4;}
    else {e.format=UINT32_MAX;e.padded_bytes=stored*4;}
    return e;
}
static inline uint32_t recomp_vertex_stream_stride(uint32_t word){return (word>>8)&255;}

static inline int recomp_vertex_interleaved_views(RecompVertexView *views,uint32_t capacity,
    const void *data,size_t bytes,const RecompVertexElement elements[16],
    const float constants[16][4],uint32_t locations,uint32_t *view_count)
{
    if(!elements || !view_count || locations>65535u)return 0;
    uint64_t stride=0;unsigned count=0;size_t required=0;int needs_data=0;
    for(unsigned a=0;a<16;++a) {
        const RecompVertexElement *e=elements+a;
        if(stride+e->padded_bytes>UINT32_MAX)return 0;
        if(locations&(1u<<a)) {
            ++count;
            if(!e->components && !e->padded_bytes) {if(!constants)return 0;}
            else {
                unsigned footprint;
                if(e->format==RECOMP_VERTEX_FLOAT32 && e->components>=1 && e->components<=4)
                    footprint=e->components*4;
                else if(e->format==RECOMP_VERTEX_RGBA8_UNORM && e->components>=1 && e->components<=4)
                    footprint=e->components;
                else if(e->format==RECOMP_VERTEX_BGRA8_UNORM && e->components==4)footprint=4;
                else if(e->format==RECOMP_VERTEX_SNORM_11_11_10 && e->components==3)footprint=4;
                else return 0;
                if(e->padded_bytes<footprint)return 0;
                required=(size_t)stride+footprint;needs_data=1;
            }
        }
        stride+=e->padded_bytes;
    }
    if(count>capacity || (count && !views) ||
       (needs_data && (!data || bytes<required || bytes>UINTPTR_MAX-(uintptr_t)data)))return 0;
    unsigned n=0;size_t offset=0;
    for(unsigned a=0;a<16;++a) {
        const RecompVertexElement *e=elements+a;
        if(locations&(1u<<a)) {
            if(!e->components && !e->padded_bytes)
                views[n++]=(RecompVertexView){constants[a],16,0,RECOMP_VERTEX_CONSTANT_FLOAT4,4};
            else views[n++]=(RecompVertexView){(const unsigned char *)data+offset,
                bytes-offset,(uint32_t)stride,e->format,e->components};
        }
        offset+=e->padded_bytes;
    }
    *view_count=count;return 1;
}
/* Borrow interleaved native float4 attributes, in ascending location order.
 * No source format/register decoding. Caller owns disjoint descriptor/count
 * output and input storage for this call; pointers are never retained. Invalid
 * footprints leave both outputs unchanged. Individual indices are checked by
 * the packer before it writes vertex output. A zero mask needs no input bytes. */
static inline int recomp_vertex_interleaved_float4(RecompVertexView *views,uint32_t capacity,
    const void *data,size_t bytes,uint32_t stride,uint32_t locations,uint32_t *view_count)
{
    if(!view_count || locations>65535u)return 0;
    uint32_t count=0,footprint=0;
    for(unsigned i=0;i<16;++i)if(locations&(1u<<i)){++count;footprint=(i+1)*16;}
    if(count>capacity || (count && (!views || !data || stride<footprint || bytes<footprint ||
            bytes>UINTPTR_MAX-(uintptr_t)data)))return 0;
    unsigned next=0;
    for(unsigned i=0;i<16;++i)if(locations&(1u<<i)) {
        size_t offset=i*16;
        views[next++]=(RecompVertexView){(const unsigned char *)data+offset,bytes-offset,
                                       stride,RECOMP_VERTEX_FLOAT32,4};
    }
    *view_count=count;return 1;
}
/* Produces dense float4 attributes in descriptor order, gathered by indices.
 * All ranges are checked before any output is written. Zero views produces
 * one zero float4 per vertex, matching an input-free shader's staging layout. */
static inline int recomp_vertex_pack_impl(void *output,size_t output_bytes,
    const RecompVertexView *views,uint32_t view_count,
    const uint32_t *indices,uint32_t count,const RecompVertexLayout *layout)
{
    if(view_count>16)return 0;
    uint32_t highest=0;
    size_t row=(view_count?view_count:1)*16;
    unsigned widths[16],locations=0;
    if(layout) {
        if(!recomp_vertex_layout_valid(layout))return 0;
        row=layout->stride;
        for(unsigned i=0;i<16;++i)if(layout->locations&(1u<<i))widths[locations++]=recomp_vertex_components(layout,i);
        if(locations!=view_count)return 0;
    } else for(unsigned i=0;i<16;++i)widths[i]=4;
    if(!output || !indices || !count || view_count>16 ||
       (view_count && !views) || count>SIZE_MAX/row ||
       output_bytes<(size_t)count*row)return 0;
    for(uint32_t i=0;i<count;++i)if(indices[i]>highest)highest=indices[i];
    for(uint32_t a=0;a<view_count;++a) {
        const RecompVertexView *v=views+a;
        uint32_t width;
        if(!v->data || !v->components || v->components>4 ||
           v->format>RECOMP_VERTEX_CONSTANT_FLOAT4)return 0;
        width=v->format==RECOMP_VERTEX_FLOAT32?v->components*4:
            v->format==RECOMP_VERTEX_CONSTANT_FLOAT4?16:4;
        if((v->format==RECOMP_VERTEX_BGRA8_UNORM && v->components!=4) ||
           (v->format==RECOMP_VERTEX_SNORM_11_11_10 && v->components!=3) ||
           (v->format==RECOMP_VERTEX_CONSTANT_FLOAT4 && v->components!=4))return 0;
        if(layout && widths[a]!=(v->format==RECOMP_VERTEX_FLOAT32 || v->format==RECOMP_VERTEX_RGBA8_UNORM?v->components:
            v->format==RECOMP_VERTEX_SNORM_11_11_10?3:4))return 0;
        if(v->format==RECOMP_VERTEX_CONSTANT_FLOAT4) {
            if(v->bytes<16)return 0;
        } else if(!v->stride || (uint64_t)highest*v->stride+width>v->bytes)return 0;
    }
    if(!view_count){memset(output,0,(size_t)count*16);return 1;}
    /* Raw float4 gathering in output row order; all ranges checked above. */
    if(!layout && view_count>1) {
        unsigned raw=1;
        for(unsigned a=0;a<view_count;++a)
            if(views[a].format!=RECOMP_VERTEX_FLOAT32 || views[a].components!=4){raw=0;break;}
        if(raw) {
            unsigned char *dst=(unsigned char *)output;
            for(uint32_t i=0;i<count;++i) {
                size_t id=indices[i];
                for(unsigned a=0;a<view_count;++a,dst+=16)
                    memcpy(dst,(const unsigned char *)views[a].data+id*views[a].stride,16);
            }
            return 1;
        }
    }
    /* Select format once per stream, outside the vertex loop. */
    unsigned offset=0;
    for(uint32_t a=0;a<view_count;++a) {
        const RecompVertexView *v=views+a;
        unsigned char *dst=(unsigned char *)output+offset;offset+=widths[a]*4;
        if(v->format==RECOMP_VERTEX_CONSTANT_FLOAT4) {
            for(uint32_t i=0;i<count;++i,dst+=row)memcpy(dst,v->data,16);
        } else if(v->format==RECOMP_VERTEX_FLOAT32) {
            const float defaults[4]={0,0,0,1};
            /* Constant byte widths let the compiler inline each copy. */
            switch(v->components) {
            case 1:
                for(uint32_t i=0;i<count;++i,dst+=row) {
                    const unsigned char *p=(const unsigned char *)v->data+(size_t)indices[i]*v->stride;
                    if(!layout)memcpy(dst,defaults,16);
                    memcpy(dst,p,4);
                }
                break;
            case 2:
                for(uint32_t i=0;i<count;++i,dst+=row) {
                    const unsigned char *p=(const unsigned char *)v->data+(size_t)indices[i]*v->stride;
                    if(!layout)memcpy(dst,defaults,16);
                    memcpy(dst,p,8);
                }
                break;
            case 3:
                for(uint32_t i=0;i<count;++i,dst+=row) {
                    const unsigned char *p=(const unsigned char *)v->data+(size_t)indices[i]*v->stride;
                    if(!layout)memcpy(dst,defaults,16);
                    memcpy(dst,p,12);
                }
                break;
            case 4:
                for(uint32_t i=0;i<count;++i,dst+=row) {
                    const unsigned char *p=(const unsigned char *)v->data+(size_t)indices[i]*v->stride;
                    memcpy(dst,p,16);
                }
                break;
            }
        } else if(v->format==RECOMP_VERTEX_BGRA8_UNORM) {
            for(uint32_t i=0;i<count;++i,dst+=row) {
                const unsigned char *p=(const unsigned char *)v->data+(size_t)indices[i]*v->stride;
                float out[4]={(float)p[2]/255.0f,(float)p[1]/255.0f,
                    (float)p[0]/255.0f,(float)p[3]/255.0f};
                memcpy(dst,out,widths[a]*4);
            }
        } else if(v->format==RECOMP_VERTEX_RGBA8_UNORM) {
            for(uint32_t i=0;i<count;++i,dst+=row) {
                const unsigned char *p=(const unsigned char *)v->data+(size_t)indices[i]*v->stride;
                float out[4]={0,0,0,1};
                for(uint32_t j=0;j<v->components;++j)out[j]=(float)p[j]/255.0f;
                memcpy(dst,out,widths[a]*4);
            }
        } else {
            for(uint32_t i=0;i<count;++i,dst+=row) {
                const unsigned char *p=(const unsigned char *)v->data+(size_t)indices[i]*v->stride;
                uint32_t packed;float out[4]={0,0,0,1};memcpy(&packed,p,4);
                for(uint32_t j=0;j<3;++j) {
                    unsigned bits=j==2?10:11,sign=1u<<(bits-1);
                    unsigned value=(packed>>(j*11))&((1u<<bits)-1);
                    int signed_value=value&sign?(int)value-(int)(1u<<bits):(int)value;
                    out[j]=(float)signed_value/(float)(sign-1);
                }
                memcpy(dst,out,widths[a]*4);
            }
        }
    }
    return 1;
}
static inline int recomp_vertex_pack(void *output,size_t bytes,const RecompVertexView *views,
    uint32_t n,const uint32_t *indices,uint32_t count)
{return recomp_vertex_pack_impl(output,bytes,views,n,indices,count,0);}
static inline int recomp_vertex_pack_layout(void *output,size_t bytes,const RecompVertexView *views,
    uint32_t n,const uint32_t *indices,uint32_t count,const RecompVertexLayout *layout)
{return layout && recomp_vertex_pack_impl(output,bytes,views,n,indices,count,layout);}
#endif
