#ifndef TEMP_MATERIAL_PROGRAM_H
#define TEMP_MATERIAL_PROGRAM_H
/* Source-independent immutable material ownership. create returns one owned
 * reference; queued work must retain its own reference before publication.
 * copy emits an owned snapshot, never a borrowed pointer. Release only after
 * the last consumer finishes using the program. Handles cannot be persisted. */
#include <stdint.h>
#include "material_graph.h"
#include "program_limits.h"
#define TEMP_MATERIAL_PROGRAM_SLOTS TEMP_RENDER_PROGRAM_SLOTS
#define TEMP_MATERIAL_PROGRAM_BYTES TEMP_RENDER_PROGRAM_BYTES
typedef uint64_t TempMaterialProgram;
typedef TempRenderProgramStats TempMaterialProgramStats;
#ifdef __cplusplus
extern "C" {
#endif
TempMaterialProgram temp_material_program_create(const RecompMaterialGraph *graph);
TempRenderProgramCreation temp_material_program_create_checked(const RecompMaterialGraph *graph);
/* Immutable reusable expression function, sharing the existing slot/payload
 * budgets. Exports have caller-defined meanings; no device/register vocabulary.
 * A function cannot be submitted as a color program until it is linked. */
TempMaterialProgram temp_material_function_create(const RecompMaterialGraph *graph,const uint16_t *exports,uint32_t count);
TempRenderProgramCreation temp_material_function_create_checked(const RecompMaterialGraph *graph,const uint16_t *exports,uint32_t count);
/* Color program retaining caller-defined expression exports in the same owned
 * graph and existing slot/payload budget. Count 1..124; color roots are preserved
 * alongside exports. Rendering copies prune export-only expressions. Function
 * copies expose exports for later linking. No additional registry slot/owner. */
TempRenderProgramCreation temp_material_program_create_exports_checked(const RecompMaterialGraph *graph,const uint16_t *exports,uint32_t count);
/* Borrowed capability query: caller must own the program throughout use. */
uint32_t temp_material_function_exports(TempMaterialProgram program);
int temp_material_function_copy(TempMaterialProgram function,RecompMaterialGraph *graph,uint16_t *exports,uint32_t count);
TempMaterialProgram temp_material_program_link(TempMaterialProgram prefix,TempMaterialProgram suffix,uint32_t inputs);
int temp_material_program_retain(TempMaterialProgram program);
int temp_material_program_release(TempMaterialProgram program);
/* Failed copy leaves destination unchanged. Successful copy zeros unused nodes. */
int temp_material_program_copy(TempMaterialProgram program,RecompMaterialGraph *graph);
/* Checks a completed color program, excluding unlinked functions. This does
 * not acquire ownership. Caller must hold its reference. */
int temp_material_program_live(TempMaterialProgram program);
/* Emits native input-ABI-v1 binding plus the graph body. HLSL=0, GLSL=1.
 * HLSL uses retained compiler contraction policy; pixel parity needs validation.
 * Reserved input slots 101..127 reject here; raw graph emission remains generic.
 * Failure clears output. Program reference must remain owned during this call. */
size_t temp_material_program_shader(TempMaterialProgram program,int glsl,char *source,size_t capacity);
/* Bounded once-consumed work tickets, independent of command/device formats.
 * enqueue acquires a new reference; caller keeps its own. take transfers that
 * ticket reference exactly once. cancel only before publication or after proving
 * no consumer can read the work; it cannot race a published consumer by policy.
 * Ticket/program generations cannot be persisted or reset. */
typedef uint64_t TempMaterialTicket;
#define TEMP_MATERIAL_TICKET_SLOTS TEMP_RENDER_TICKET_SLOTS
TempMaterialTicket temp_material_program_enqueue(TempMaterialProgram program);
TempMaterialProgram temp_material_program_take(TempMaterialTicket ticket);
int temp_material_program_cancel(TempMaterialTicket ticket);
uint32_t temp_material_program_pending(void);
/* Caller-backed ordered queue. Each unused work cell is sixteen zeroed bytes,
 * aligned to four bytes, disjoint from every queued cell and this queue. The
 * queue owns a separately retained program; enqueue returns a nonwrapping
 * sequence, take transfers that reference once, in order, to the consumer.
 * Callers serialize publication and preserve cell storage until take returns.
 * Link words belong exclusively to this API: never read/copy them concurrently.
 * Initialize the queue once to zero; never reset/copy it. Drain before destroying
 * the queue or cell storage. Failed calls leave queue/cells/ownership unchanged.
 * No node allocation or fixed ticket-slot array. No device/source addresses. */
#include "program_queue.h"
#define TEMP_MATERIAL_WORK_BYTES TEMP_PROGRAM_WORK_BYTES
#define TEMP_MATERIAL_QUEUE_MAX_SEQUENCE TEMP_PROGRAM_QUEUE_MAX_SEQUENCE
typedef TempProgramQueue TempMaterialQueue;
uint64_t temp_material_queue_enqueue(TempMaterialQueue *queue,void *work,TempMaterialProgram program);
TempMaterialProgram temp_material_queue_take(TempMaterialQueue *queue,void *work,TempMaterialProgram expected,uint64_t sequence);
/* Aggregate registry statistics: material and vertex programs share budgets. */
void temp_material_program_stats(TempMaterialProgramStats *stats);
#ifdef __cplusplus
}
#endif
#endif
