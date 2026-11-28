#ifndef RECOMP_DEFERRED_RELEASE_H
#define RECOMP_DEFERRED_RELEASE_H
#include <stdint.h>
/* Serialized, source-independent release queues with borrowed owner storage.
 * No allocation, source layouts, device instructions or handle truncation.
 * Flush must synchronously create space before append. The owner supplies its
 * capacity and validates storage; callbacks may switch storage/banks, so do not
 * cache an entry/count/slot across callbacks. Zero handles append nothing.
 */
typedef struct {
    uint32_t (*count)(void *context);
    void (*flush)(void *context);
    void (*append)(void *context,uint64_t handle);
} RecompDeferredAppendOps;
static inline int recomp_deferred_release_append(const RecompDeferredAppendOps *ops,
        void *context,uint64_t handle,uint32_t capacity) {
    if(!ops || !ops->count || !ops->flush || !ops->append || !capacity)return 0;
    if(!handle)return 1;
    if(ops->count(context)>=capacity)ops->flush(context);
    ops->append(context,handle);return 1;
}
/* Drain starts with a known pending entry, AFTER the owner confirms completion.
 * Destruction precedes clearing; callbacks can change the live queue and count.
 * Advance re-resolves pending state; an empty/zero entry is still cleared.
 * The owner resets its count/dirty state after this visitor completes. It must
 * bound the traversal, finish synchronously and preserve serialized ownership.
 * This policy does not itself acquire a fence or make a GPU resource safe.
 */
typedef struct {
    uint64_t (*load)(void *context);
    void (*release)(void *context,uint64_t handle);
    void (*clear)(void *context);
    int (*advance)(void *context);
} RecompDeferredDrainOps;
static inline int recomp_deferred_release_drain(const RecompDeferredDrainOps *ops,
        void *context) {
    if(!ops || !ops->load || !ops->release || !ops->clear || !ops->advance)return 0;
    do {
        uint64_t handle=ops->load(context);
        if(handle)ops->release(context,handle);
        ops->clear(context);
    } while(ops->advance(context));
    return 1;
}
#endif
