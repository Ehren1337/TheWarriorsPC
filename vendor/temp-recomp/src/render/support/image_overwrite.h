#ifndef RECOMP_IMAGE_OVERWRITE_H
#define RECOMP_IMAGE_OVERWRITE_H
#include <stdint.h>
/* Host byte footprints only. A full overwrite can supersede a pending image
 * only after its owner has ruled out observable completion and partial writes.
 * This helper neither grants CPU access nor removes synchronization barriers. */
typedef struct {
    uintptr_t base;
    uint64_t row_pitch;
    uint32_t row_bytes,rows;
} RecompImageFootprint;
static inline int recomp_image_footprint_valid(const RecompImageFootprint *p)
{
    if(!p || !p->base || !p->row_bytes || !p->rows || p->row_pitch<p->row_bytes)return 0;
    uint64_t room=(uint64_t)(UINTPTR_MAX-p->base);
    if(p->row_bytes>room)return 0;
    return p->rows==1 || p->row_pitch<=(room-p->row_bytes)/(p->rows-1);
}
static inline int recomp_image_overwrite_covers(const RecompImageFootprint *next,
                                               const RecompImageFootprint *previous)
{
    return recomp_image_footprint_valid(next) && recomp_image_footprint_valid(previous) &&
        next->base==previous->base && next->row_pitch==previous->row_pitch &&
        next->row_bytes>=previous->row_bytes && next->rows>=previous->rows;
}
#endif
