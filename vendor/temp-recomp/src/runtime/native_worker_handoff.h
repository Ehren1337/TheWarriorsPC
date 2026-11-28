#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*TempWorkerCallback)(void *context,uint64_t value);
/* One process-wide serial worker. Bind/pump/unbind run on that worker only.
 * Dispatch borrows callback/context until it returns. No allocation per job,
 * GPU work, guest ABI, source addresses or implicit interrupt is involved.
 * Wake/context remain alive until successful unbind. Wake must not throw.
 * Reentrant dispatch from the worker rejects before accepting any work. */
int temp_worker_handoff_bind(void (*wake)(void *),void *context);
int temp_worker_handoff_unbind(void);
int temp_worker_handoff_ready(void);
/* Returns0 only before accepting the request. An accepted request waits for
 * its callback to return; no timeout may abandon borrowed caller storage.
 * Callbacks must not throw or wait for work from the blocked producer. */
int temp_worker_handoff_dispatch(TempWorkerCallback callback,void *context,uint64_t value);
/* Optional service runs on the dispatching thread outside the lock while it
 * waits. Allows an image owner to publish data requested by the worker. Service
 * must not throw, dispatch recursively or wait for the blocked worker. */
int temp_worker_handoff_dispatch_serviced(TempWorkerCallback callback,void *context,uint64_t value,
    void (*service)(void *),void *service_context);
/* Executes at most one request outside the channel lock. */
int temp_worker_handoff_pump(void);
uint32_t temp_worker_handoff_storage_bytes(void);
#ifdef __cplusplus
}
#endif
