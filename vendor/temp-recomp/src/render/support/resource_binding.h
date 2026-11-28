#ifndef RECOMP_RESOURCE_BINDING_H
#define RECOMP_RESOURCE_BINDING_H
#include <stdint.h>
/* Serialized resource-owner policy. Handles are opaque; source layouts, device
 * storage and deferred GPU retirement belong to the owner's callbacks.
 * Retain precedes reading the old binding: both may alias. Rebinding the same
 * handle still balances retain/release. Null handles mean unbind. */
typedef struct RecompResourceBindingOps {
    void (*retain)(void *context, uint64_t resource);
    uint64_t (*current)(void *context);
    void (*release)(void *context, uint64_t resource);
    void (*commit)(void *context, uint64_t resource);
} RecompResourceBindingOps;
static inline int recomp_resource_bind(const RecompResourceBindingOps *ops,
                                      void *context, uint64_t resource)
{
    uint64_t previous;
    if (!ops || !ops->retain || !ops->current || !ops->release || !ops->commit)
        return 0;
    if (resource) ops->retain(context, resource);
    previous = ops->current(context);
    if (previous) ops->release(context, previous);
    ops->commit(context, resource);
    return 1;
}
#endif
