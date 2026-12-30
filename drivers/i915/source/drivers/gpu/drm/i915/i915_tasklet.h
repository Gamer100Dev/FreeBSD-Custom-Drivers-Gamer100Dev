/* SPDX-License-Identifier: MIT */
/*
 * Copyright © 2022 Intel Corporation
 */

#ifndef __I915_TASKLET_H__
#define __I915_TASKLET_H__

#include "i915_defer.h"
#include <linux/interrupt.h>

static inline void tasklet_lock(struct i915_defer *t)
{
	while (!i915_defer_trylock(t))
		cpu_relax();
}

static inline bool tasklet_is_locked(const struct i915_defer *t)
{
#ifdef __linux__
	return test_bit(TASKLET_STATE_RUN, &t->state);
#elif defined(__FreeBSD__)
	/* Both EXEC and LOOP own the callback. */
	return (atomic_load_acq_int(&t->state) & I915_OWNER) != 0;
#endif
}

static inline void __tasklet_disable_sync_once(struct i915_defer *t)
{
	if (!atomic_fetch_inc(&t->count))
		i915_defer_wait(t);
}

static inline bool __tasklet_is_enabled(const struct i915_defer *t)
{
	return !atomic_read(&t->count);
}

static inline bool __tasklet_enable(struct i915_defer *t)
{
	return atomic_dec_and_test(&t->count);
}

static inline bool __tasklet_is_scheduled(struct i915_defer *t)
{
#ifdef __linux__
	return test_bit(TASKLET_STATE_SCHED, &t->state);
#elif defined(__FreeBSD__)
	return (atomic_load_acq_int(&t->state) & I915_KICK) != 0;
#endif
}

#endif /* __I915_TASKLET_H__ */
