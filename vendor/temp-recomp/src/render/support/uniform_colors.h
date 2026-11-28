#ifndef RECOMP_UNIFORM_COLORS_H
#define RECOMP_UNIFORM_COLORS_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
/* Eighteen float4 colors. The API accepts BGRA8 source bytes; it does not know
 * GPU registers, source instructions, objects or addresses. No owned storage.
 * COLUMN_8X2 imports a pair of eight-color columns into interleaved rows. */
enum {RECOMP_UNIFORM_LINEAR=0,RECOMP_UNIFORM_COLUMN_8X2=1};
static inline int recomp_uniform_colors_valid(uint32_t first,uint32_t count,uint32_t layout) {
    uint32_t maximum=layout==RECOMP_UNIFORM_LINEAR?18:layout==RECOMP_UNIFORM_COLUMN_8X2?16:0;
    return count && first<maximum && count<=maximum-first;
}
static inline int recomp_uniform_colors_write(void *storage,size_t bytes,uint32_t first,uint32_t count,uint32_t layout,const void *bgra8) {
    if(!storage || bytes<18*16 || !bgra8 || !recomp_uniform_colors_valid(first,count,layout))return 0;
    /* Callers must retain the complete input until return and prevent overlap
     * with the float output. Wire consumers borrow a separate queue payload. */
    uintptr_t a=(uintptr_t)storage,b=(uintptr_t)bgra8;
    if(a>UINTPTR_MAX-18*16 || b>UINTPTR_MAX-count*4 || (a<b+count*4 && b<a+18*16))return 0;
    for(uint32_t i=0;i<count;++i) {
        uint32_t value,slot=first+i;memcpy(&value,(const uint8_t *)bgra8+i*4,4);
        if(layout==RECOMP_UNIFORM_COLUMN_8X2)slot=(slot%8)*2+slot/8;
        float color[4]={((value>>16)&255)/255.0f,((value>>8)&255)/255.0f,(value&255)/255.0f,(value>>24)/255.0f};
        memcpy((uint8_t *)storage+slot*16,color,16);
    }return 1;
}
/* Native ordered scatter: explicit slots and BGRA8 values, no source methods.
 * Validate the whole borrowed input before mutation; repeated slots are applied
 * in order (last value wins). No allocations or extra uniform banks. */
typedef struct {uint32_t slot,bgra8;} RecompUniformColorUpdate;
static inline int recomp_uniform_colors_scatter(void *storage,size_t bytes,
    const RecompUniformColorUpdate *updates,uint32_t count) {
    if(!storage || bytes<18*16 || !updates || !count || count>18)return 0;
    uintptr_t a=(uintptr_t)storage,b=(uintptr_t)updates;
    if(a>UINTPTR_MAX-18*16 || b>UINTPTR_MAX-count*sizeof(*updates) ||
       (a<b+count*sizeof(*updates) && b<a+18*16))return 0;
    for(uint32_t i=0;i<count;++i) {
        RecompUniformColorUpdate u;memcpy(&u,(const uint8_t *)updates+i*sizeof(u),sizeof(u));
        if(u.slot>=18)return 0;
    }
    for(uint32_t i=0;i<count;++i) {
        RecompUniformColorUpdate u;memcpy(&u,(const uint8_t *)updates+i*sizeof(u),sizeof(u));
        float color[4]={((u.bgra8>>16)&255)/255.0f,((u.bgra8>>8)&255)/255.0f,
            (u.bgra8&255)/255.0f,(u.bgra8>>24)/255.0f};
        memcpy((uint8_t *)storage+u.slot*16,color,16);
    }return 1;
}
/* Direct native fanout: one scalar BGRA8 value, eighteen native destination bits.
 * No source command/address enters the API. Validate before changing storage.
 * Equal adjacent updates can share conversion; unselected bytes remain exact. */
static inline int recomp_uniform_color_repeat(void *storage,size_t bytes,uint32_t mask,uint32_t bgra8) {
    if(!storage || bytes<18*16 || !mask || (mask&~0x3ffffu) || (uintptr_t)storage>UINTPTR_MAX-18*16)return 0;
    float color[4]={((bgra8>>16)&255)/255.0f,((bgra8>>8)&255)/255.0f,(bgra8&255)/255.0f,(bgra8>>24)/255.0f};
    for(unsigned slot=0;mask;++slot,mask>>=1)if(mask&1)memcpy((uint8_t *)storage+slot*16,color,16);
    return 1;
}
#endif
