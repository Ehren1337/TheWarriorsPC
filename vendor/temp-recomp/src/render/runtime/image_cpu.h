#ifndef TEMP_IMAGE_CPU_H
#define TEMP_IMAGE_CPU_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* One serialized renderer, two backing sections, up to three pending image spans.
 * All views must describe the same section offset zero. Caller owns mappings.
 * Private publication views must never be exposed to CPU/guest consumers and
 * must remain mapped and uniformly writable until stop succeeds. */
#define TEMP_IMAGE_CPU_SPANS 3
#define TEMP_IMAGE_CPU_BANKS 2
#define TEMP_IMAGE_CPU_ALIASES 32
typedef struct TempImageCpuAlias {void *base;size_t bytes;} TempImageCpuAlias;
typedef struct TempImageCpuBank {
    void *publication;size_t bytes;unsigned count;
    TempImageCpuAlias aliases[TEMP_IMAGE_CPU_ALIASES];
} TempImageCpuBank;
typedef struct TempImageCpuSpan {const void *base;size_t bytes;} TempImageCpuSpan;
typedef struct TempImageCpuStats {
    uint64_t parks,reuses,rejected,faults,requests,publications,failures;
} TempImageCpuStats;
/* Opt-in diagnostics only; configure while stopped. Timers exclude publisher
 * work and the renderer's GPU wait. Existing counters retain their ABI. */
typedef struct TempImageCpuProfile {
    double validation_seconds,protect_seconds,restore_seconds;
    uint64_t queries,protects,restores;
} TempImageCpuProfile;
/* Opt-in caller provenance shares the existing profile enable policy. Fixed
 * rows aggregate requests, not physical download bytes. All-bank barriers use
 * UINT32_MAX bank. No pointer dereference, symbol lookup or allocation here. */
#define TEMP_IMAGE_CPU_ACCESS_ROWS 16
enum TempImageCpuAccessKind {TEMP_IMAGE_CPU_READ=1,TEMP_IMAGE_CPU_WRITE=2,
    TEMP_IMAGE_CPU_BARRIER=3,TEMP_IMAGE_CPU_ALL=4};
typedef struct TempImageCpuAccess {
    uint64_t caller,count,requested_bytes,last_offset;uint32_t kind,bank;
} TempImageCpuAccess;
typedef struct TempImageCpuAccessStats {uint64_t recorded,overflow;} TempImageCpuAccessStats;
int temp_image_cpu_access_snapshot(unsigned slot,TempImageCpuAccess *access);
void temp_image_cpu_access_stats(TempImageCpuAccessStats *stats);
/* Optional provenance for wrappers; caller is diagnostic metadata only. */
int temp_image_cpu_barrier_at(const void *base,size_t bytes,uintptr_t caller);
int temp_image_cpu_profile_enable(int enabled);
void temp_image_cpu_profile_stats(TempImageCpuProfile *profile);
/* Bind on the actual graphics thread before processing commands. */
void temp_image_cpu_bind_thread(void);
int temp_image_cpu_start(const TempImageCpuBank *banks,unsigned count,
                         int (*publish)(void *),void *context);
/* Original two-attachment park retains its exact existing-lease contract. */
int temp_image_cpu_park(const TempImageCpuSpan *spans,unsigned count);
/* Grow ownership to a union of up to three spans without exposing old pages.
 * Every existing range must remain covered; failure preserves the old lease. */
int temp_image_cpu_extend(const TempImageCpuSpan *spans,unsigned count);
/* Pump pending CPU requests on the graphics thread, never on a producer. */
int temp_image_cpu_pump(void);
/* Successful explicit publication restores every protected alias. */
void temp_image_cpu_complete(void);
/* Before protection, release, mapping replacement or allocator reuse. */
int temp_image_cpu_barrier(const void *base,size_t bytes);
int temp_image_cpu_barrier_all(void);
/* Renderer publication only. Ordinary readers keep canonical addresses. */
void *temp_image_cpu_publication(const void *base,size_t bytes);
int temp_image_cpu_managed(const void *base,size_t bytes);
int temp_image_cpu_stop(void);
void temp_image_cpu_stats(TempImageCpuStats *stats);
#ifdef __cplusplus
}
#endif
#endif
