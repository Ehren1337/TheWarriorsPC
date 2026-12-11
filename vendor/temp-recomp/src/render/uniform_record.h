#ifndef TEMP_UNIFORM_RECORD_H
#define TEMP_UNIFORM_RECORD_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Native transport schema1. The numeric kind preserves existing native queue
 * records; it is not a console GPU opcode. No device, addresses or allocation.
 * A consumer chooses its vector capacity. Borrowed data must remain stable
 * during the call. Reject alias/wrap/capacity errors before any output write. */
#define TEMP_UNIFORM_RECORD_KIND 0x55524267u
typedef struct {uint32_t kind,first,words;} TempUniformRecord;
static inline size_t temp_uniform_record_bytes(uint32_t first,uint32_t words,uint32_t vectors) {
    if(!words || first>=vectors || (uint64_t)first*4+words>(uint64_t)vectors*4 ||
       (uint64_t)words*4+sizeof(TempUniformRecord)>SIZE_MAX)return 0;
    return sizeof(TempUniformRecord)+(size_t)words*4;
}
/* Preflight is side-effect free. Values may change before writing, but pointer,
 * extent and storage ownership must remain stable through the write call. */
static inline size_t temp_uniform_record_validate(void *output,size_t capacity,uint32_t first,
    const void *values,size_t source_bytes,uint32_t words,uint32_t vectors) {
    size_t bytes=temp_uniform_record_bytes(first,words,vectors),payload=(size_t)words*4;
    if(!bytes || !output || !values || capacity<bytes || source_bytes<payload ||
       (uintptr_t)output>UINTPTR_MAX-bytes || (uintptr_t)values>UINTPTR_MAX-payload)return 0;
    uintptr_t a=(uintptr_t)output,b=(uintptr_t)values;
    if(a<b+payload && b<a+bytes)return 0;
    return bytes;
}
static inline int temp_uniform_record_write(void *output,size_t capacity,uint32_t first,
    const void *values,size_t source_bytes,uint32_t words,uint32_t vectors) {
    size_t bytes=temp_uniform_record_validate(output,capacity,first,values,source_bytes,words,vectors);
    if(!bytes)return 0;
    size_t payload=(size_t)words*4;
    TempUniformRecord record={TEMP_UNIFORM_RECORD_KIND,first,words};
    memcpy(output,&record,sizeof(record));
    memcpy((unsigned char *)output+sizeof(record),values,payload);return 1;
}
#endif
