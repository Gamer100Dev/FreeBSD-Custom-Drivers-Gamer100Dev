/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <drm/drm_call.h>
#include <sys/systm.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/sleepqueue.h>
#include <linux/wait.h>

/* Queue lock precedes sleep chain lock. Keep the existing task address as
 * the wake channel so independent FreeBSD file/poll callbacks interoperate.
 * An early notification publishes TASK_WAKING before dropping the chain. */
static int
notify_task(struct task_struct *td, unsigned mask)
{
	int accepted;

	sleepq_lock(td);
	accepted = (get_task_state(td) & mask) != 0;
	if (accepted) {
		set_task_state(td, TASK_WAKING);
		sleepq_signal(td, SLEEPQ_SLEEP, 0, 0);
	}
	sleepq_release(td);
	return accepted;
}

void
drm_wait_notify(wait_queue_head_t *head, unsigned mask, bool all, bool locked)
{
	wait_queue_t *it, *next;
	int result;

	if (!locked)
		spin_lock(&head->lock);
	list_for_each_entry_safe(it, next, &head->task_list, task_list) {
		/* Callbacks may remove and free their own node. */
		result = it->func ? it->func(it, mask, 0, NULL) :
		    notify_task(it->private, mask);
		if (result < 0 || (result && !all))
			break;
	}
	if (!locked)
		spin_unlock(&head->lock);
}

static inline int
block_channel(void *task, unsigned *statep, long left, spinlock_t *interlock)
{
	bool timed = left != MAX_SCHEDULE_TIMEOUT;
	int error = 0, state;
	bool intr;

	if (interlock)
		spin_unlock_irq(interlock);
	sleepq_lock(task);
	state = *statep;
	if (state == TASK_WAKING || state == TASK_RUNNING || left <= 0) {
		sleepq_release(task);
	} else {
		intr = (state & TASK_INTERRUPTIBLE) != 0;
		sleepq_add(task, NULL, "drmwait", SLEEPQ_SLEEP |
		    (intr ? SLEEPQ_INTERRUPTIBLE : 0), 0);
		if (timed)
			sleepq_set_timeout(task, MIN(left, INT_MAX));
		DROP_GIANT();
		if (timed)
			error = intr ? sleepq_timedwait_sig(task, 0) :
			    sleepq_timedwait(task, 0);
		else if (intr)
			error = sleepq_wait_sig(task, 0);
		else
			sleepq_wait(task, 0);
		PICKUP_GIANT();
	}
	if (interlock)
		spin_lock_irq(interlock);
	if (error == 0 || error == EWOULDBLOCK)
		return 0;
	drm_call_interrupted(error);
	return -ERESTARTSYS;
}

static int
wake_channel(wait_queue_t *entry, unsigned mask, int flags, void *key)
{
	struct drm_sleep *w = container_of(entry, struct drm_sleep, entry);
	int accepted;

	sleepq_lock(w);
	accepted = (w->state & mask) != 0;
	if (accepted) {
		w->state = TASK_WAKING;
		list_del_init(&entry->task_list);
		sleepq_signal(w, SLEEPQ_SLEEP, 0, 0);
	}
	sleepq_release(w);
	return accepted;
}

void
drm_sleep_arm(wait_queue_head_t *head, struct drm_sleep *w, unsigned state)
{
	if (!w->entry.func) {
		INIT_LIST_HEAD(&w->entry.task_list);
		w->entry.func = wake_channel;
	}
	spin_lock(&head->lock);
	if (list_empty(&w->entry.task_list))
		list_add(&w->entry.task_list, &head->task_list);
	w->state = state;
	spin_unlock(&head->lock);
	atomic_thread_fence_seq_cst();
}

void
drm_sleep_end(wait_queue_head_t *head, struct drm_sleep *w)
{
	spin_lock(&head->lock);
	if (!list_empty(&w->entry.task_list))
		list_del_init(&w->entry.task_list);
	spin_unlock(&head->lock);
}

int
drm_sleep_block(struct drm_sleep *w, long left, spinlock_t *interlock)
{
	return block_channel(w, &w->state, left, interlock);
}
