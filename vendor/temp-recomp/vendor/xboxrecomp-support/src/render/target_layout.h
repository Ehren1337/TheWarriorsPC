#ifndef RECOMP_TARGET_LAYOUT_H
#define RECOMP_TARGET_LAYOUT_H
#include <stdint.h>
/* Physical storage layout, independent of the source GPU register encoding.
 * Address, pitch and read/write ownership remain the caller's contract. */
typedef struct {uint32_t color_bytes,depth_bytes,tiled,samples_x,samples_y;} RecompTargetLayout;
static inline int recomp_target_layout_valid(const RecompTargetLayout *p) {
    return p && (p->color_bytes==1 || p->color_bytes==2 || p->color_bytes==4) &&
        (p->depth_bytes==0 || p->depth_bytes==2 || p->depth_bytes==4) && p->tiled<=1 &&
        ((p->samples_x==1 && p->samples_y==1) || (p->samples_x==2 && (p->samples_y==1 || p->samples_y==2)));
}
static inline int recomp_target_layout_gpu(const RecompTargetLayout *p) {
    return recomp_target_layout_valid(p) && p->color_bytes==4 && !p->tiled;
}
static inline int recomp_target_storage_bytes(const RecompTargetLayout *p,uint32_t height,uint32_t pitch,uint64_t *bytes) {
    if(!bytes || !recomp_target_layout_valid(p) || !height || !pitch)return 0;
    uint64_t n=(uint64_t)height*p->samples_y*pitch;if(n>UINT32_MAX)return 0;*bytes=n;return 1;
}
#endif
