#ifndef RECOMP_INDEX_SEGMENT_H
#define RECOMP_INDEX_SEGMENT_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>
enum RecompIndexSegmentFormat {RECOMP_INDEX_PAIRS_U16=1,RECOMP_INDEX_U32=2};
/* Borrowed index assembly; drop complete pairs at capacity exactly as the
 * reference does. No allocation, address decoding or topology changes. */
static inline int recomp_index_segment_append(uint32_t *output,uint32_t capacity,
    uint32_t *used,uint32_t format,const void *data,uint32_t words) {
    if(!output || !used || *used>capacity || (words && !data) ||
       (format!=RECOMP_INDEX_PAIRS_U16 && format!=RECOMP_INDEX_U32))return 0;
    uint32_t n=*used;
    for(uint32_t i=0;i<words;++i) {
        if(format==RECOMP_INDEX_PAIRS_U16) {
            if(capacity-n<2)continue;
            uint16_t a,b;memcpy(&a,(const uint8_t *)data+i*4,2);memcpy(&b,(const uint8_t *)data+i*4+2,2);
            output[n++]=a;output[n++]=b;
        } else if(n<capacity) {uint32_t value;memcpy(&value,(const uint8_t *)data+i*4,4);output[n++]=value;}
    }
    *used=n;return 1;
}
#endif
