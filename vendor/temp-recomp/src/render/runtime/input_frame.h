/* Opaque-owner frame input baseline. No console addresses, float arithmetic,
 * allocations, polling or callbacks. Caller supplies four readable/writable words. */
#ifndef TEMP_INPUT_FRAME_H
#define TEMP_INPUT_FRAME_H
#include <stdint.h>
#include <string.h>
typedef struct {
    uint64_t owner;
    uint32_t frame,previous[4],initialized;
} TempInputFrame;
static inline int temp_input_frame_previous(TempInputFrame *state,uint64_t owner,
        uint32_t frame,const uint32_t *previous,uint32_t *retained) {
    if(!state || !owner || !previous || !retained)return 0;
    uintptr_t s=(uintptr_t)state,p=(uintptr_t)previous,r=(uintptr_t)retained;
    if(s>UINTPTR_MAX-sizeof(*state) || p>UINTPTR_MAX-16 || r>UINTPTR_MAX-16 || ((p|r)&3))return 0;
    if((p<s+sizeof(*state) && s<p+16) || (r<s+sizeof(*state) && s<r+16))return 0;
    uint32_t value[4];memcpy(value,previous,sizeof(value));
    if(!state->initialized || state->owner!=owner || state->frame!=frame) {
        state->owner=owner;state->frame=frame;state->initialized=1;
        memcpy(state->previous,value,sizeof(value));
    }
    memcpy(retained,state->previous,sizeof(value));return 1;
}
/* Union observed event bits across repeated samples in one owner/frame.
 * Caller supplies event words, not current levels. Frame/owner change clears
 * the union. Original masks and final levels remain the consumer's policy. */
static inline int temp_input_frame_bits(TempInputFrame *state,uint64_t owner,
        uint32_t frame,const uint32_t *events,uint32_t *retained) {
    if(!state || !owner || !events || !retained)return 0;
    uintptr_t s=(uintptr_t)state,p=(uintptr_t)events,r=(uintptr_t)retained;
    if(s>UINTPTR_MAX-sizeof(*state) || p>UINTPTR_MAX-16 || r>UINTPTR_MAX-16 || ((p|r)&3))return 0;
    if((p<s+sizeof(*state) && s<p+16) || (r<s+sizeof(*state) && s<r+16))return 0;
    uint32_t value[4];memcpy(value,events,sizeof(value));
    if(!state->initialized || state->owner!=owner || state->frame!=frame) {
        state->owner=owner;state->frame=frame;state->initialized=1;
        memcpy(state->previous,value,sizeof(value));
    } else {
        for(unsigned i=0;i<4;++i)state->previous[i]|=value[i];
    }
    memcpy(retained,state->previous,sizeof(value));return 1;
}
#endif
