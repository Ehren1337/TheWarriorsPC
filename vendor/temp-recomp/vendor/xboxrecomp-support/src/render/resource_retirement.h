#ifndef RECOMP_RESOURCE_RETIREMENT_H
#define RECOMP_RESOURCE_RETIREMENT_H
#include <stdint.h>
/* Source-independent serialized resource ownership. Handles are opaque; this
 * service allocates no storage and knows no source resource flags or allocators.
 * Callers must remove other owners first. Wait completes all resource users;
 * detach removes current owner records; backing is resolved AFTER those effects.
 * Callbacks must finish synchronously, must not throw/reenter this retirement,
 * and must not free the object before release_object. GPU lifetime belongs to
 * their owner, not this ordering policy. An owned zero allocation is permitted.
 */
typedef struct {uint64_t handle;uint32_t owned;} RecompResourceAllocation;
typedef struct {
    void (*wait)(void *context,uint64_t resource);
    void (*detach)(void *context,uint64_t resource);
    RecompResourceAllocation (*backing)(void *context,uint64_t resource);
    void (*release_backing)(void *context,uint64_t allocation);
    void (*release_object)(void *context,uint64_t resource);
} RecompResourceRetirementOps;
enum {RECOMP_RESOURCE_RETIRE_WAIT=1};
/* Zero rejects before any callback. Successful retirement cannot be retried.
 * Validation includes callbacks that a current borrowed allocation won't use:
 * detach may change ownership before backing is resolved. */
static inline int recomp_resource_retire(const RecompResourceRetirementOps *ops,
        void *context,uint64_t resource,uint32_t flags) {
    if(!ops || !resource || (flags&~RECOMP_RESOURCE_RETIRE_WAIT) ||
       !ops->detach || !ops->backing || !ops->release_backing || !ops->release_object ||
       ((flags&RECOMP_RESOURCE_RETIRE_WAIT) && !ops->wait))return 0;
    if(flags&RECOMP_RESOURCE_RETIRE_WAIT)ops->wait(context,resource);
    ops->detach(context,resource);
    RecompResourceAllocation backing=ops->backing(context,resource);
    if(backing.owned)ops->release_backing(context,backing.handle);
    ops->release_object(context,resource);
    return 1;
}
#endif
