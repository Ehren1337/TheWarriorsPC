#ifndef TEMP_VERTEX_PROGRAM_H
#define TEMP_VERTEX_PROGRAM_H
/* Immutable native vertex expressions; no source/device registers or addresses.
 * Input stays immutable during create; output owns a compact snapshot. Existing
 * material/vertex programs share 192 slots, 512 KiB payload and 64 work tickets.
 * These limits exclude allocator bookkeeping, temporary emission and GPU objects.
 * create returns one reference; consumers retain before publication and release
 * after use. Handles/generations cannot be persisted or reset. No graphics API
 * or source opcode import happens here; import belongs in the source adapter. */
#include "vertex_graph.h"
#include "program_limits.h"
typedef uint64_t TempVertexProgram;
typedef uint64_t TempVertexTicket;
#include "program_queue.h"
typedef TempProgramQueue TempVertexQueue;
#ifdef __cplusplus
extern "C" {
#endif
TempVertexProgram temp_vertex_program_create(const RecompVertexGraph *graph);
TempRenderProgramCreation temp_vertex_program_create_checked(const RecompVertexGraph *graph);
int temp_vertex_program_retain(TempVertexProgram program);
int temp_vertex_program_release(TempVertexProgram program);
int temp_vertex_program_live(TempVertexProgram program);
/* Required live attributes; failure leaves output unchanged. */
int temp_vertex_program_attributes(TempVertexProgram program,uint32_t *attributes);
/* Failure leaves destination unchanged; success zeros unused nodes. */
int temp_vertex_program_copy(TempVertexProgram program,RecompVertexGraph *graph);
/* Native software fallback evaluates the same immutable expressions as the GPU.
 * Caller owns its program; inputs stay stable until return. Outputs may alias
 * input arrays. Failure preserves output. Uses bounded automatic scratch only. */
int temp_vertex_program_evaluate(TempVertexProgram program,const float attributes[16][4],
                                const float uniforms[192][4],float outputs[16][4]);
/* Native function with explicit attributes/uniforms/outputs: HLSL=0, GLSL=1.
 * Failure clears output. Caller owns its program throughout emission. */
size_t temp_vertex_program_shader(TempVertexProgram program,int glsl,char *source,size_t capacity);
/* enqueue retains separately; take transfers exactly once. Wrong-kind APIs
 * cannot consume tickets. Cancel only before publication or after proving that
 * no consumer can access the work; never race cancellation against consumption. */
TempVertexTicket temp_vertex_program_enqueue(TempVertexProgram program);
TempVertexProgram temp_vertex_program_take(TempVertexTicket ticket);
int temp_vertex_program_cancel(TempVertexTicket ticket);
/* Pending and statistics cover the entire shared registry, not just vertices. */
/* Caller-backed queue follows program_queue.h storage/publication rules.
 * Wrong-kind consumption leaves the cell and its owned reference intact. */
uint64_t temp_vertex_queue_enqueue(TempVertexQueue *queue,void *work,TempVertexProgram program);
TempVertexProgram temp_vertex_queue_take(TempVertexQueue *queue,void *work,uint64_t sequence);
uint32_t temp_vertex_program_pending(void);
void temp_vertex_program_stats(TempRenderProgramStats *stats);
#ifdef __cplusplus
}
#endif
/* Serialized producer-owned lease. Zero-initialize; each nonzero cell owns one
 * reference. Cells must not overlap. The program registry remains thread-safe,
 * but callers synchronize access to these cells. No source/API/game semantics.
 * set retains before replacing; rejection preserves the old cell. move transfers
 * one owned reference without a fallible retain after publication. Clearing a
 * producer never cancels independently published queue/consumer references. */
typedef struct {TempVertexProgram program;} TempVertexLease;
static inline void temp_vertex_lease_clear(TempVertexLease *lease) {
    if(!lease)return;
    TempVertexProgram old=lease->program;lease->program=0;
    if(old)temp_vertex_program_release(old);
}
static inline int temp_vertex_lease_set(TempVertexLease *lease,TempVertexProgram program) {
    if(!lease || !temp_vertex_program_retain(program))return 0;
    TempVertexProgram old=lease->program;lease->program=program;
    if(old)temp_vertex_program_release(old);
    return 1;
}
static inline void temp_vertex_lease_move(TempVertexLease *dest,TempVertexLease *source) {
    if(!dest || !source || dest==source)return;
    temp_vertex_lease_clear(dest);dest->program=source->program;source->program=0;
}
#endif
