#ifndef RECOMP_IMAGE_RESIDENCY_H
#define RECOMP_IMAGE_RESIDENCY_H
#include <stdint.h>
/* Native allocation-owner policy only. No images, device handles, content
 * versions or platform encodings. The owner still protects bound resources.
 * GreedyDual size/frequency keeps frequently sampled small allocations while
 * eviction inflation ages retained entries; it never changes image contents. */
typedef struct {uint64_t priority;uint32_t frequency,reserved;} RecompImageResidencyRow;
typedef struct {uint64_t inflation;RecompImageResidencyRow *rows;uint32_t count;} RecompImageResidency;
static inline int recomp_image_residency_valid(const RecompImageResidency *p,uint32_t slot)
{return p && p->rows && p->count && p->count<=4096 && slot<p->count;}
static inline int recomp_image_residency_evict(RecompImageResidency *p,uint32_t slot)
{
    if(!recomp_image_residency_valid(p,slot))return 0;
    RecompImageResidencyRow *r=&p->rows[slot];
    if(r->frequency && r->priority>p->inflation)p->inflation=r->priority;
    *r=(RecompImageResidencyRow){0};return 1;
}
static inline int recomp_image_residency_touch(RecompImageResidency *p,uint32_t slot,uint64_t bytes,int replacement)
{
    if(!recomp_image_residency_valid(p,slot) || !bytes || replacement<0 || replacement>1)return 0;
    if(replacement)recomp_image_residency_evict(p,slot);
    RecompImageResidencyRow *r=&p->rows[slot];
    if(r->frequency<UINT32_MAX)++r->frequency;
    uint64_t density=((uint64_t)r->frequency*1048576)/bytes;
    if(!density)density=1;
    r->priority=density>UINT64_MAX-p->inflation?UINT64_MAX:p->inflation+density;
    return 1;
}
#endif
