/* SPDX-License-Identifier: MIT */
#ifndef I915_DEFER_H
#define I915_DEFER_H

#include <linux/interrupt.h>
#ifdef __FreeBSD__
#include <sys/taskqueue.h>

/* Bit 0 is an owed pass, bit 1 is exclusive callback ownership.
 * WAIT is only a wakeup hint, never a request to execute. */
enum { I915_KICK = 1, I915_OWNER = 2, I915_SLEEPER = 4 };
struct i915_defer {
	struct task task;
	struct taskqueue *queue;
	void (*callback)(struct i915_defer *);
	volatile u_int state;
	atomic_t count;
};

int i915_defer_init(void);
void i915_defer_fini(void);
int i915_completion_start(void);
void i915_active_quiesce(void);
void i915_defer_quiesce(void);
void i915_defer_setup(struct i915_defer *, void (*)(struct i915_defer *), bool);
void i915_defer_schedule(struct i915_defer *);
void i915_defer_unlock(struct i915_defer *);
void i915_defer_wait(struct i915_defer *);
void i915_defer_drain(struct i915_defer *);

static inline bool i915_defer_trylock(struct i915_defer *t)
{
	return atomic_cmpset_acq_int(&t->state, 0, I915_OWNER);
}

static inline void i915_defer_disable(struct i915_defer *t)
{
	atomic_inc(&t->count);
	barrier();
}

static inline void i915_defer_enable(struct i915_defer *t)
{
	if (atomic_dec_and_test(&t->count))
		i915_defer_schedule(t);
}
#else
#define i915_defer tasklet_struct
#define i915_defer_setup(t, fn, ct) tasklet_setup(t, fn)
#define i915_defer_schedule tasklet_hi_schedule
#define i915_defer_disable tasklet_disable_nosync
#define i915_defer_enable tasklet_enable
#define i915_defer_trylock tasklet_trylock
#define i915_defer_unlock tasklet_unlock
#define i915_defer_wait tasklet_unlock_spin_wait
#define i915_defer_drain tasklet_kill
#endif
#endif
