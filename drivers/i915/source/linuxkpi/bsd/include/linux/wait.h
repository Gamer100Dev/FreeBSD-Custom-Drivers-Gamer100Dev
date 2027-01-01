/* SPDX-License-Identifier: MIT */
#ifndef DRM_FREEBSD_WAIT_H
#define DRM_FREEBSD_WAIT_H
#include_next <linux/wait.h>
#ifdef DRM_NATIVE_FREEBSD
void drm_wait_notify(wait_queue_head_t *, unsigned, bool, bool);
#undef wake_up
#undef wake_up_all
#undef wake_up_locked
#undef wake_up_all_locked
#undef wake_up_interruptible
#undef wake_up_interruptible_all
#define wake_up(q) drm_wait_notify(q,TASK_NORMAL,false,false)
#define wake_up_all(q) drm_wait_notify(q,TASK_NORMAL,true,false)
#define wake_up_locked(q) drm_wait_notify(q,TASK_NORMAL,false,true)
#define wake_up_all_locked(q) drm_wait_notify(q,TASK_NORMAL,true,true)
#define wake_up_interruptible(q) drm_wait_notify(q,TASK_INTERRUPTIBLE,false,false)
#define wake_up_interruptible_all(q) drm_wait_notify(q,TASK_INTERRUPTIBLE,true,false)
/* Preserve the budget across spurious wakes, including wrap of ticksl. */
static inline long
drm_wait_remaining(long budget, unsigned long start)
{
	unsigned long spent;

	if (budget == MAX_SCHEDULE_TIMEOUT)
		return budget;
	spent = ticksl - start;
	return budget <= 0 || spent >= (unsigned long)budget ? 0 : budget - spent;
}

/* Short-lived predicate waits need no task or thread allocation.
 * The queue lock serializes list membership, the sleep chain covers
 * the handoff from the predicate test to actual blocking. */
struct drm_sleep {
	wait_queue_t entry;
	unsigned state;
};
void drm_sleep_arm(wait_queue_head_t *, struct drm_sleep *, unsigned);
void drm_sleep_end(wait_queue_head_t *, struct drm_sleep *);
int drm_sleep_block(struct drm_sleep *, long, spinlock_t *);

#undef __wait_event_common
#define __wait_event_common(queue, predicate, budget, state, interlock) ({ \
	struct drm_sleep _drm_entry = {0}; \
	wait_queue_head_t *_drm_head = &(queue); \
	long _drm_limit = (budget), _drm_ret; \
	unsigned long _drm_start = ticksl; \
	int _drm_intr = 0; \
	for (;;) { \
		drm_sleep_arm(_drm_head, &_drm_entry, (state)); \
		_drm_ret = drm_wait_remaining(_drm_limit, _drm_start); \
		if (predicate) { \
			if (_drm_limit == MAX_SCHEDULE_TIMEOUT) _drm_ret = 0; \
			else if (!_drm_ret) _drm_ret = 1; \
			break; \
		} \
		if (_drm_intr || !_drm_ret) { _drm_ret = _drm_intr; break; } \
		_drm_intr = drm_sleep_block(&_drm_entry, _drm_ret, (interlock)); \
	} \
	drm_sleep_end(_drm_head, &_drm_entry); \
	_drm_ret; \
})
#endif
#endif
