#ifndef TEMP_RECOMP_FRAME_CLOCK_H
#define TEMP_RECOMP_FRAME_CLOCK_H
#include <stdint.h>
#ifdef __cplusplus
#include <cmath>
extern "C" {
#else
#include <math.h>
#endif

/* Zero-initialize before first use. No host timer, renderer, heap or game
 * addresses: callers supply elapsed seconds, fixed tick length and stall cap.
 * Rendering can run at its own rate. The game adapter decides where to apply
 * frame seconds versus whole ticks; this module does not discover that adapter.
 */
typedef struct TempFrameClock {
    double pending_ticks;
    float tick_seconds;
    float seconds;
    uint32_t ticks;
} TempFrameClock;

static inline int temp_frame_clock_finite(float value) {
#ifdef __cplusplus
    return std::isfinite(value);
#else
    return isfinite(value);
#endif
}

static inline void temp_frame_clock_advance(TempFrameClock* clock, float elapsed,
                                           float tick_seconds, uint32_t max_ticks) {
    if (!clock) return;
    clock->seconds = 0;
    clock->ticks = 0;
    if (!temp_frame_clock_finite(tick_seconds) || tick_seconds <= 0 ||
        tick_seconds > 1 || !max_ticks || max_ticks > 65535) return;
    if (clock->tick_seconds != tick_seconds) {
        clock->pending_ticks = 0;
        clock->tick_seconds = tick_seconds;
    }
    if (!temp_frame_clock_finite(elapsed) || elapsed <= 0) return;
    const float maximum = (float)max_ticks * tick_seconds;
    if (elapsed > maximum) elapsed = maximum;
    clock->seconds = elapsed;
    clock->pending_ticks += (double)elapsed / tick_seconds;
    clock->ticks = (uint32_t)clock->pending_ticks;
    clock->pending_ticks -= clock->ticks;
}
#ifdef __cplusplus
}
#endif
#endif
