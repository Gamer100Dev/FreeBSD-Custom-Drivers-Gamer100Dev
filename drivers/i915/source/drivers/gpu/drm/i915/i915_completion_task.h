/* SPDX-License-Identifier: MIT */
#ifndef I915_COMPLETION_TASK_H
#define I915_COMPLETION_TASK_H
#ifdef __FreeBSD__
#include <sys/taskqueue.h>

/* One-shot callbacks may release their own storage. TASK_INIT points
 * directly at the handler. No wrapper may touch the object afterwards.
 */
extern struct taskqueue *i915_completion_queue, *i915_render_queue;
#define i915_completion_task task
#define I915_COMPLETION_FN(name, arg) static void name(void *arg, int pending)
#define i915_completion_init(t, fn) TASK_INIT(t, 0, fn, t)
static inline bool i915_completion_queue_work(struct task *task)
{
	return taskqueue_enqueue_flags(i915_completion_queue, task,
				       TASKQUEUE_FAIL_IF_PENDING) == 0;
}
#else
#include <linux/irq_work.h>
#define i915_completion_task irq_work
#define I915_COMPLETION_FN(name, arg) static void name(struct irq_work *arg)
#define i915_completion_init init_irq_work
#define i915_completion_queue_work irq_work_queue
#endif
#endif
