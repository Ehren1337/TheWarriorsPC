#ifndef TEMP_RECOMP_DEADLINE_H
#define TEMP_RECOMP_DEADLINE_H
#include <stdint.h>

/* Convert an NT-style due time (100 ns; negative relative, otherwise absolute)
 * to a steady-clock deadline in nanoseconds. Absolute times use the caller's
 * matching system-clock sample. Clamp beyond the steady clock's representable
 * future rather than overflowing a long/infinite wait into an expired one.
 * No clock queries, storage, OS calls or game-specific values. */
static inline int64_t temp_deadline_from_100ns(int64_t steady_ns,
                                             int64_t system_100ns,
                                             int64_t due_100ns) {
    uint64_t ticks;
    if (due_100ns < 0)
        ticks = UINT64_C(0) - (uint64_t)due_100ns;
    else if (due_100ns <= system_100ns)
        ticks = 0;
    else
        ticks = (uint64_t)due_100ns - (uint64_t)system_100ns;

    const uint64_t room = (uint64_t)INT64_MAX - (uint64_t)steady_ns;
    if (ticks > room / UINT64_C(100)) return INT64_MAX;
    const uint64_t delta = ticks * UINT64_C(100);
    if (steady_ns >= 0) return steady_ns + (int64_t)delta;

    /* Avoid an out-of-range unsigned-to-signed cast, including INT64_MIN. */
    uint64_t magnitude = UINT64_C(0) - (uint64_t)steady_ns;
    if (delta >= magnitude) return (int64_t)(delta - magnitude);
    magnitude -= delta;
    return magnitude == (UINT64_C(1) << 63) ? INT64_MIN : -(int64_t)magnitude;
}
#endif
