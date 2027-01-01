/* SPDX-License-Identifier: MIT */
#ifndef DRM_FREEBSD_WW_H
#define DRM_FREEBSD_WW_H
#include_next <linux/ww_mutex.h>
#ifdef DRM_NATIVE_FREEBSD
#include <drm/drm_call.h>
/* The shared sx_chain owns cycle detection. Publish the ticket only
 * after acquisition and retain FreeBSD restart disposition on signals. */
static inline int
drm_ww_enter(struct ww_mutex *lock, struct ww_acquire_ctx *ticket, bool intr)
{
	int error;
	if (MUTEX_SKIP())
		return 0;
	error = sx_chain_acquire(&lock->base.sx, &lock->condvar, intr);
	if (!error)
		lock->ctx = ticket;
	else if (intr && (error == EINTR || error == ERESTART)) {
		drm_call_interrupted(error);
		return -EINTR;
	}
	return -error;
}
#define ww_mutex_lock(l,c) drm_ww_enter(l,c,false)
#define ww_mutex_lock_interruptible(l,c) drm_ww_enter(l,c,true)
#endif
#endif
