#ifndef RECOMP_IMAGE_CONTENT_H
#define RECOMP_IMAGE_CONTENT_H
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
/* Serialized immutable byte ownership. Zero initialize; do not copy owners.
 * Caller controls lifetime and total residency budget. Replacement failure
 * preserves the old payload; replacement may borrow bytes from that payload. */
typedef struct { uint8_t *data; size_t bytes; } RecompImageContent;
static inline void recomp_image_content_release(RecompImageContent *owner)
{
    free(owner->data);owner->data=NULL;owner->bytes=0;
}
static inline int recomp_image_content_matches(const RecompImageContent *owner,
                                               const void *data,size_t bytes)
{
    return owner->bytes==bytes && (!bytes || (owner->data && data &&
           !memcmp(owner->data,data,bytes)));
}
static inline int recomp_image_content_replace(RecompImageContent *owner,
                                               const void *data,size_t bytes,
                                               size_t budget)
{
    if(bytes>budget || (bytes && !data))return 0;
    if(!bytes){recomp_image_content_release(owner);return 1;}
    uint8_t *copy=(uint8_t *)malloc(bytes);if(!copy)return 0;
    memcpy(copy,data,bytes);recomp_image_content_release(owner);
    owner->data=copy;owner->bytes=bytes;return 1;
}
#endif
