#ifndef TEMP_ATTRIBUTE_RECORD_H
#define TEMP_ATTRIBUTE_RECORD_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Native schema1: up to16 attributes and raw float2/3/4 or RGBA8 payload.
 * No console commands, device, address, allocation or retained ownership. */
enum TempAttributeFormat {TEMP_ATTRIBUTE_FLOAT2=1,TEMP_ATTRIBUTE_FLOAT3,
    TEMP_ATTRIBUTE_FLOAT4,TEMP_ATTRIBUTE_RGBA8};
#define TEMP_ATTRIBUTE_RECORD_KIND 0x005242a3u
static inline size_t temp_attribute_payload_bytes(uint32_t format){
    return format==1?8:format==2?12:format==3?16:format==4?4:0;
}
static inline uint32_t temp_attribute_header(uint32_t attribute,uint32_t format){
    return attribute<16 && temp_attribute_payload_bytes(format)?
        TEMP_ATTRIBUTE_RECORD_KIND|((attribute|(format<<4))<<24):0;
}
static inline size_t temp_attribute_validate(void *output,size_t capacity,uint32_t attribute,
    uint32_t format,const void *values,size_t source_bytes){
    size_t payload=temp_attribute_payload_bytes(format),bytes=4+payload;
    if(!temp_attribute_header(attribute,format) || !output || !values || capacity<bytes ||
       source_bytes<payload || (uintptr_t)output>UINTPTR_MAX-bytes ||
       (uintptr_t)values>UINTPTR_MAX-payload)return 0;
    uintptr_t a=(uintptr_t)output,b=(uintptr_t)values;
    return a<b+payload && b<a+bytes?0:bytes;
}
static inline int temp_attribute_write(void *output,size_t capacity,uint32_t attribute,
    uint32_t format,const void *values,size_t source_bytes){
    if(!temp_attribute_validate(output,capacity,attribute,format,values,source_bytes))return 0;
    uint32_t header=temp_attribute_header(attribute,format);
    memcpy(output,&header,4);memcpy((unsigned char *)output+4,values,temp_attribute_payload_bytes(format));
    return 1;
}
#endif
