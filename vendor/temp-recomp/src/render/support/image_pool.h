#ifndef RECOMP_IMAGE_POOL_H
#define RECOMP_IMAGE_POOL_H
#include "image.h"
/* Select an existing native allocation to overwrite. This policy owns no
 * images, memory, source encodings or device objects. The renderer must protect
 * every image selected for its current submission and serialize updates. */
enum RecompImageReuseFlags {RECOMP_IMAGE_LIVE=1,RECOMP_IMAGE_PINNED=2,RECOMP_IMAGE_RETIRING=4};
typedef struct {RecompImageDesc image;uint64_t used;uint32_t flags;} RecompImageReuseInfo;
typedef int (*RecompImageReuseRead)(void *context,uint32_t slot,RecompImageReuseInfo *out);
static inline int recomp_image_same_allocation(const RecompImageDesc *a,const RecompImageDesc *b)
{
    return a->width==b->width && a->height==b->height && a->levels==b->levels && a->layers==b->layers &&
        a->format==b->format && a->usage==b->usage && a->bindings==b->bindings && a->cpu_access==b->cpu_access;
}
/* Return count when reuse is unnecessary/unavailable or inputs are invalid.
 * Preserve ordinary caching while slots and byte budget permit growth. */
static inline uint32_t recomp_image_reuse_select(const RecompImageDesc *request,
    uint64_t bytes,uint64_t occupied,uint64_t budget,uint32_t count,RecompImageReuseRead read,void *context)
{
    if(!recomp_image_valid(request) || !bytes || bytes>budget || !count || count>4096 || !read)return count;
    int full=1,retiring=0;uint32_t best=count;uint64_t oldest=0;
    for(uint32_t i=0;i<count;++i) {
        RecompImageReuseInfo info={0};if(!read(context,i,&info) || (info.flags&~7u))return count;
        if(!(info.flags&RECOMP_IMAGE_LIVE)){full=0;continue;}
        if(info.flags&RECOMP_IMAGE_PINNED)continue;
        int matches=recomp_image_same_allocation(request,&info.image);
        if((info.flags&RECOMP_IMAGE_RETIRING) && !matches)retiring=1;
        if(matches && (best==count || info.used<oldest)){best=i;oldest=info.used;}
    }
    if(!full && !retiring && occupied<=budget && bytes<=budget-occupied)return count;
    return best;
}
#endif
