#ifndef RECOMP_IMMEDIATE_ATTRIBUTES_H
#define RECOMP_IMMEDIATE_ATTRIBUTES_H
#include <stdint.h>
#include <string.h>
/* Borrowed attribute state only; no source encodings or owned buffers. */
enum RecompImmediateFormat {RECOMP_IMMEDIATE_FLOAT2=1,RECOMP_IMMEDIATE_FLOAT3,RECOMP_IMMEDIATE_FLOAT4,RECOMP_IMMEDIATE_RGBA8_UNORM};
enum RecompPrimitiveAssembly {RECOMP_ASSEMBLY_TRIANGLES=0,RECOMP_ASSEMBLY_TRIANGLE_STRIP,RECOMP_ASSEMBLY_TRIANGLE_FAN,RECOMP_ASSEMBLY_QUADS,RECOMP_ASSEMBLY_QUAD_STRIP,RECOMP_ASSEMBLY_POLYGON};
static inline uint32_t recomp_immediate_payload_bytes(uint32_t format) {
    return format==RECOMP_IMMEDIATE_FLOAT2?8:format==RECOMP_IMMEDIATE_FLOAT3?12:format==RECOMP_IMMEDIATE_FLOAT4?16:format==RECOMP_IMMEDIATE_RGBA8_UNORM?4:0;
}
/* Returns 0 rejection, 1 attribute update, 2 completed position. Publish only
 * complete records. Preserve float bits, including NaNs and signed zero. */
static inline int recomp_immediate_update(float attributes[16][4],uint32_t attribute,uint32_t format,const void *data,uint32_t bytes) {
    uint32_t required=recomp_immediate_payload_bytes(format);
    if(!attributes || !data || attribute>=16 || !required || bytes!=required)return 0;
    float lanes[4];
    if(format==RECOMP_IMMEDIATE_RGBA8_UNORM) {
        uint32_t packed;memcpy(&packed,data,4);
        for(unsigned i=0;i<4;++i)lanes[i]=(float)((packed>>(i*8))&255)/255.0f;
    } else {
        lanes[2]=0;lanes[3]=1;memcpy(lanes,data,required);
    }
    memcpy(attributes[attribute],lanes,sizeof(lanes));return attribute?1:2;
}
#endif
