#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define TEMP_COMPLETION_JOB_SLOTS 64
/* Native completion owns a copied request and a one-shot ticket, not its
 * destination. Caller keeps destination/observer context alive until execute
 * or successful cancel returns. Producer publishes tickets through its own
 * ordered queue. Renderer executes in that queue's order after preceding work.
 * No GPU/source formats, handles, registers, game addresses or heap buffers. */
typedef struct TempCompletionRequest32 {
    volatile uint32_t *destination;
    void (*before_signal)(void *context,uint64_t value);
    void *context;
    uint64_t observer_value;
    uint32_t completed;
} TempCompletionRequest32;
uint64_t temp_completion_enqueue32(const TempCompletionRequest32 *request);
/* Callback-only completion uses the SAME bounded registry and ordering/claim
 * contract. finish receives destination==NULL and must establish full required
 * work/data visibility before callback runs on the completing thread. Context
 * stays borrowed until execution/cancel returns. No implicit guest dispatch. */
uint64_t temp_completion_enqueue_callback(void (*callback)(void *,uint64_t),
    void *context,uint64_t value);
/* finish must establish preceding work/data visibility. A failed finish retires
 * the ticket without observer/signal; caller must stop, never acknowledge/retry.
 * Callbacks execute without the registry lock. Duplicate/stale tickets reject. */
int temp_completion_execute32(uint64_t ticket,int (*finish)(void *),void *context);
/* Borrow the registry-owned immutable request only during finish. Allows a
 * native backend to establish visibility for the actual signal destination.
 * Same claim/order/failure contract; callback must not retain this pointer. */
int temp_completion_execute32_with_request(uint64_t ticket,
    int (*finish)(void *,const TempCompletionRequest32 *),void *context);
int temp_completion_cancel32(uint64_t ticket);
/* Read-only admission for callback-only consumers. Does not claim/cancel a
 * ticket. An accepted queue still owns its lifetime until execute/cancel. */
int temp_completion_callback_pending(uint64_t ticket);
uint32_t temp_completion_pending_jobs(void);
uint32_t temp_completion_job_storage_bytes(void);
#ifdef __cplusplus
}
#endif
