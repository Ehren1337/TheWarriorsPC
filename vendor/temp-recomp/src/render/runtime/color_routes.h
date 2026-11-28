#ifndef TEMP_COLOR_ROUTES_H
#define TEMP_COLOR_ROUTES_H
#include <stdint.h>
#include <stddef.h>
/* Native route IDs: bounded borrowed four-bit selectors, explicit output mask.
 * No console banks, addresses, commands, allocations or retained pointers.
 * Invalid selectors reject without changing output; input/output may overlap. */
static inline int temp_color_route_mask(const uint8_t *selectors,size_t count,uint8_t match,uint32_t *out) {
    if(!selectors || !out || !count || count>32 || match>15 ||
       (uintptr_t)selectors>UINTPTR_MAX-count || (uintptr_t)out>UINTPTR_MAX-4)return 0;
    uint32_t mask=0;
    for(size_t i=0;i<count;++i) {
        uint8_t value=selectors[i];if(value>15)return 0;
        if(value==match)mask|=1u<<i;
    }
    *out=mask;return 1;
}
#endif
