#ifndef RECOMP_SURFACE_TRANSFER_H
#define RECOMP_SURFACE_TRANSFER_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Borrowed two-lane 32-bit rows. Rotation describes byte placement, not a
 * source GPU format. Supported rotations are 0/8/16/24 bits left. All ranges
 * must be readable/writable, nonoverlapping, and contain count complete pixels.
 * Never touches padding or a byte beyond either row. No ownership/allocation.
 * Zero count permits null pointers. Invalid arguments are rejected unchanged. */
int recomp_surface_pair_write32(uint8_t *dst,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation);
unsigned recomp_surface_pair_match32(const uint8_t *interleaved,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation);
/* Baseline uses SSE2 where available, scalar otherwise; exact reference path. */
int recomp_surface_pair_write32_baseline(uint8_t *dst,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation);
unsigned recomp_surface_pair_match32_baseline(const uint8_t *interleaved,const uint8_t *a,const uint8_t *b,unsigned count,unsigned rotation);
/* Includes CPU and OS YMM-state support. Four cached bytes; no heap state. */
int recomp_surface_pair_avx2(void);
#ifdef __cplusplus
}
#endif
#endif
