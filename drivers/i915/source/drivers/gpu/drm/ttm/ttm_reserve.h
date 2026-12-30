/* SPDX-License-Identifier: GPL-2.0 OR MIT */
#ifndef TTM_RESERVE_H
#define TTM_RESERVE_H

#ifdef DRM_NATIVE_FREEBSD
#include <sys/sx_chain.h>

/*
 * Use the same FreeBSD wait graph and CV as dma_resv_unlock().  The
 * reservation's ticket is published only after exclusive acquisition.
 * Keep the original BSD signal disposition for the outer file ioctl,
 * which already has its own task.  Native callers have no such boundary
 * and must not allocate a task to report a failed lock acquisition.
 */
static inline int
ttm_resv_intr(struct dma_resv *resv, struct ww_acquire_ctx *ticket)
{
	struct ww_mutex *lock = &resv->lock;
	struct task_struct *task;
	int error;

	if (MUTEX_SKIP())
		return (0);
	error = sx_chain_acquire(&lock->base.sx, &lock->condvar, true);
	if (error == 0)
		lock->ctx = ticket;
	else if (error == EINTR || error == ERESTART) {
		task = curthread->td_lkpi_task;
		if (task != NULL)
			task->bsd_interrupt_value = -error;
		return (-EINTR);
	}
	return (-error);
}

/* Both the initial attempt and the slow retry after dropping all
 * reservations enter the same cycle-detecting native lock operation.
 */
static inline int
ttm_reserve_bo(struct ttm_buffer_object *bo, bool intr, bool nowait,
    struct ww_acquire_ctx *ticket)
{
	int error;

	if (nowait) {
		if (WARN_ON(ticket))
			return (-EBUSY);
		return (dma_resv_trylock(bo->base.resv) ? 0 : -EBUSY);
	}
	error = intr ? ttm_resv_intr(bo->base.resv, ticket) :
	    dma_resv_lock(bo->base.resv, ticket);
	return (error == -EINTR ? -ERESTARTSYS : error);
}
#endif
#endif
