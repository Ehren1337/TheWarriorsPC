#ifndef RECOMP_VECTOR_UNIFORM_H
#define RECOMP_VECTOR_UNIFORM_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Three raw IEEE float components. No normalization, source enums, addresses,
 * allocation or pointers retained. Preserve NaN payloads and signed zero. */
typedef struct {uint32_t bits[3],fields;} RecompVectorUniform;
static inline int recomp_vector_uniform_component(RecompVectorUniform *out,unsigned lane,uint32_t bits) {
    if(!out || lane>=3 || (uintptr_t)out>UINTPTR_MAX-sizeof(*out))return 0;
    out->bits[lane]=bits;out->fields|=1u<<lane;return 1;
}
static inline int recomp_vector_uniform_write(RecompVectorUniform *out,const void *xyz) {
    if(!out || !xyz || (uintptr_t)out>UINTPTR_MAX-sizeof(*out) || (uintptr_t)xyz>UINTPTR_MAX-12)return 0;
    uint32_t bits[3];memcpy(bits,xyz,12);memcpy(out->bits,bits,12);out->fields=7;return 1;
}
#endif
