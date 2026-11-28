#pragma once
#include <stdint.h>
/* Modular sequence-window comparison. issued is a fixed published watermark;
 * target/completed are in that window. No device or source-console encodings. */
static inline int temp_completion_reached32(uint32_t issued,uint32_t target,uint32_t completed)
{ return (uint32_t)(issued-target)>=(uint32_t)(issued-completed); }
static inline int temp_completion_reached64(uint64_t issued,uint64_t target,uint64_t completed)
{ return (uint64_t)(issued-target)>=(uint64_t)(issued-completed); }
#ifdef __cplusplus
extern "C" {
#endif
/* Serialized publishers must signal only after work/data visibility is complete.
 * Caller owns aligned address storage until every waiter returns. Result output
 * must be separate storage. Success=1, invalid/unsupported/OS failure=0.
 * Windows implementation sleeps on address changes; timed rechecks tolerate
 * legacy publishers. This service neither submits work nor completes GPU work. */
int temp_completion_wait32(volatile uint32_t *address,uint32_t issued,uint32_t target,uint32_t *completed);
int temp_completion_wait64(volatile uint64_t *address,uint64_t issued,uint64_t target,uint64_t *completed);
int temp_completion_signal32(volatile uint32_t *address,uint32_t completed);
int temp_completion_signal64(volatile uint64_t *address,uint64_t completed);
uint32_t temp_completion_waiter_count(void);
#ifdef __cplusplus
}
#endif
