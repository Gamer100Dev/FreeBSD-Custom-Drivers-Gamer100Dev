/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <drm/drm_call.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/sleepqueue.h>
#include <linux/sched.h>
#include <linux/mutex.h>
#include <linux/completion.h>

/* Serialize tokens, wait registration and final timeout test on the
 * same chain as external producers. UINT_MAX is a persistent broadcast. */
static int
take_locked(struct completion *c)
{
	if (c->done == 0)
		return 0;
	if (c->done != UINT_MAX)
		c->done--;
	return 1;
}

int
drm_completion_try(struct completion *c)
{
	int ready;

	sleepq_lock(c);
	ready = take_locked(c);
	sleepq_release(c);
	return ready;
}

void
drm_completion_post(struct completion *c, int all)
{
	sleepq_lock(c);
	if (all)
		c->done = UINT_MAX;
	else if (c->done != UINT_MAX)
		c->done++;
	if (sleepq_sleepcnt(c, 0) != 0) {
		if (all)
			sleepq_broadcast(c, SLEEPQ_SLEEP, 0, 0);
		else
			sleepq_signal(c, SLEEPQ_SLEEP, 0, 0);
	}
	sleepq_release(c);
}

/* Bound each callout to INT_MAX ticks. Re-evaluate the original budget
 * after a competing waiter consumes a token. A zero budget is a poll. */
long
drm_completion_wait(struct completion *c, int intr, int timed, unsigned long budget)
{
	int error = 0, flags = SLEEPQ_SLEEP | (intr ? SLEEPQ_INTERRUPTIBLE : 0);
	unsigned long start = timed ? (unsigned long)ticks : 0;
	unsigned long left = MIN(budget, (unsigned long)LONG_MAX);

	if (SCHEDULER_STOPPED())
		return 0;
	for (;;) {
		sleepq_lock(c);
		if (timed) {
			unsigned int now = (unsigned int)ticks;
			unsigned int elapsed = now - (unsigned int)start;

			left -= MIN(left, (unsigned long)elapsed);
			start = now;
		}
		if (take_locked(c)) {
			sleepq_release(c);
			return timed ? MAX(left, 1UL) : 0;
		}
		if (error || (timed && !left)) {
			sleepq_release(c);
			if (error) {
				drm_call_interrupted(error);
				return -ERESTARTSYS;
			}
			return 0;
		}
		sleepq_add(c, NULL, "drmcomp", flags, 0);
		if (timed)
			sleepq_set_timeout(c, MIN(left, (unsigned long)INT_MAX));
		DROP_GIANT();
		if (timed)
			error = intr ? sleepq_timedwait_sig(c, 0) :
			    sleepq_timedwait(c, 0);
		else if (intr)
			error = sleepq_wait_sig(c, 0);
		else
			sleepq_wait(c, 0);
		PICKUP_GIANT();
		if (timed && error == EWOULDBLOCK)
			error = 0;
	}
}

/* DRM ioctl dispatch needs the actual restart vs interruption error. */
int
drm_sx_interrupted(int error)
{
	drm_call_interrupted(error);
	return -EINTR;
}
