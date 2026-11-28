#ifndef TEMP_RENDER_PROGRAM_LIMITS_H
#define TEMP_RENDER_PROGRAM_LIMITS_H
#include <stdint.h>
/* One bounded registry is shared by game factories and native consumers.
 * Urbz apartment/Neon/return exhausted 256 KiB at 82 live slots; 54 checked
 * creates then failed for payload capacity. Raise the requested-payload ceiling
 * to 512 KiB and leave room for those owners with 192 slots. Payload is allocated
 * on demand, not reserved up front. Versus 96 slots this adds 3072 fixed slot
 * bytes on MSVC; no graph arithmetic, GPU buffers or handle-layout change.
 * These limits are coverage bounds, not a guarantee for every game. */
#define TEMP_RENDER_PROGRAM_SLOTS 192u
#if TEMP_RENDER_PROGRAM_SLOTS < 1 || TEMP_RENDER_PROGRAM_SLOTS > 255
#error Native program capacity must fit the existing eight-bit handle index
#endif
#define TEMP_RENDER_PROGRAM_BYTES (512u*1024u)
#define TEMP_RENDER_TICKET_SLOTS 64u
/* Applications may reduce startup budgets within the compiled ceilings.
 * Configure before starting producers; any successful creation permanently
 * freezes the limits, even after every owner retires. No generation reset,
 * allocation, eviction or graph changes. Invalid/late calls change nothing. */
typedef struct {uint32_t slots,payload_bytes;} TempRenderProgramLimits;
#ifdef __cplusplus
extern "C" {
#endif
int temp_render_program_limits_configure(uint32_t slots,uint32_t payload_bytes);
TempRenderProgramLimits temp_render_program_limits(void);
#ifdef __cplusplus
}
#endif
/* Creation reports describe this exact attempt, not a later global sample.
 * Returned by value: no output alias, allocation, retained pointer or game data.
 * Pool values are captured under the registry lock; payload excludes allocator
 * bookkeeping. Existing handle-only APIs retain their ownership contract. */
enum TempRenderProgramFailure {
    TEMP_RENDER_PROGRAM_OK, TEMP_RENDER_PROGRAM_INPUT,
    TEMP_RENDER_PROGRAM_COMPACTION, TEMP_RENDER_PROGRAM_REFERENCES,
    TEMP_RENDER_PROGRAM_SLOTS_FULL, TEMP_RENDER_PROGRAM_PAYLOAD_FULL,
    TEMP_RENDER_PROGRAM_ALLOCATION
};
typedef struct {
    uint64_t program;
    uint32_t failure,requested_bytes,live,payload_bytes;
} TempRenderProgramCreation;
/* Optional caller-owned diagnostics, serialized by that caller. No factory
 * storage or per-draw polling. Reasons are indexed failure-1, excluding OK. */
typedef struct {
    uint64_t reasons[6];
    uint32_t failure,requested_bytes,live,payload_bytes;
} TempRenderProgramFailures;
static inline void temp_render_program_observe_failure(TempRenderProgramFailures *out,TempRenderProgramCreation value) {
    if(!out || value.program || !value.failure || value.failure>TEMP_RENDER_PROGRAM_ALLOCATION)return;
    ++out->reasons[value.failure-1];out->failure=value.failure;
    out->requested_bytes=value.requested_bytes;out->live=value.live;out->payload_bytes=value.payload_bytes;
}
typedef struct {
    uint64_t created,shared,retained,released,rejected;
    uint32_t live,payload_bytes;
} TempRenderProgramStats;
#endif
