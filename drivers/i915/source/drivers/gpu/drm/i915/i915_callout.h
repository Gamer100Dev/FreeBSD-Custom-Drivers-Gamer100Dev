/* SPDX-License-Identifier: MIT */
#ifndef I915_CALLOUT_H
#define I915_CALLOUT_H

#include <sys/param.h>
#include <sys/limits.h>
#include <sys/libkern.h>
#include <sys/kernel.h>
#include <sys/callout.h>

struct intel_engine_execlists;

/* A fired deadline stays armed until the scheduler consumes it. */
struct i915_el_deadline {
	struct callout event;
	struct intel_engine_execlists *owner;
	bool armed;
};

/* Round housekeeping delays to the same power-of-two bucket as before.
 * Coalescing is inappropriate for timeslice and frequency deadlines.
 */
static inline unsigned long
i915_coalesce_ticks(unsigned long delay)
{
	unsigned long mask = (1UL << fls(hz - 1)) - 1;

	return (delay + mask) & ~mask;
}

static inline int
i915_deadline_ticks(unsigned long timeout)
{
	unsigned long now = ticksl;
	unsigned long delay = i915_coalesce_ticks(now + timeout) - now;

	if (delay < timeout || delay > INT_MAX)
		return INT_MAX;
	return delay ? (int)delay : 1;
}

static inline int
i915_ms_ticks(unsigned long ms)
{
	unsigned long rate = hz;

	if (ms > ((uint64_t)INT_MAX * 1000) / rate)
		return INT_MAX;
	return (int)(((uint64_t)ms * rate + 999) / 1000);
}
#endif
