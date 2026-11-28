#ifndef RECOMP_DENSE_KEY_LOOKUP_H
#define RECOMP_DENSE_KEY_LOOKUP_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Borrowed unique-key rows, first four bytes = uint32 key, count <=65535.
 * Caller owns count*stride readable bytes, separate zero-initialized cache,
 * and serialized access. Rows may be appended/reset/reused; every hit checks
 * current count and key. Cache is advisory, never owns rows or changes them.
 * Return count for missing/invalid input. No allocation or source GPU types. */
typedef struct {uint16_t slots[64];} RecompDenseKeyLookup64;
/* Advisory read/remember operations also permit duplicate keys. They never
 * scan or establish identity/content: caller validates the complete row before
 * accepting a hint. Reset/reused rows and bucket collisions safely miss. */
static inline uint32_t recomp_dense_key_hint(const RecompDenseKeyLookup64 *cache,
    const void *rows,uint32_t count,uint32_t stride,uint32_t key)
{
    if(!cache || !rows || count>65535u || stride<4u ||
       (uint64_t)count*stride>SIZE_MAX)return count;
    uint32_t index=cache->slots[(key*0x9e3779b9u)>>26],value;
    if(!index || index>count)return count;
    memcpy(&value,(const unsigned char *)rows+(size_t)(index-1)*stride,4);
    return value==key?index-1:count;
}
static inline void recomp_dense_key_forget(RecompDenseKeyLookup64 *cache,uint32_t key)
{
    if(cache)cache->slots[(key*0x9e3779b9u)>>26]=0;
}
static inline int recomp_dense_key_remember(RecompDenseKeyLookup64 *cache,
    const void *rows,uint32_t count,uint32_t stride,uint32_t key,uint32_t index)
{
    if(!cache || !rows || count>65535u || stride<4u || index>=count ||
       (uint64_t)count*stride>SIZE_MAX)return 0;
    uint32_t value;memcpy(&value,(const unsigned char *)rows+(size_t)index*stride,4);
    if(value!=key)return 0;
    cache->slots[(key*0x9e3779b9u)>>26]=(uint16_t)(index+1);return 1;
}
static inline uint32_t recomp_dense_key_find(RecompDenseKeyLookup64 *cache,
    const void *rows,uint32_t count,uint32_t stride,uint32_t key)
{
    if(!cache || !rows || count>65535u || stride<4u ||
       (uint64_t)count*stride>SIZE_MAX)return count;
    uint32_t bucket=(key*0x9e3779b9u)>>26,index=cache->slots[bucket],value;
    const unsigned char *data=(const unsigned char *)rows;
    if(index && index<=count){
        memcpy(&value,data+(size_t)(index-1)*stride,4);
        if(value==key)return index-1;
    }
    for(index=0;index<count;++index){
        memcpy(&value,data+(size_t)index*stride,4);
        if(value==key){cache->slots[bucket]=(uint16_t)(index+1);return index;}
    }
    return count;
}
#endif
