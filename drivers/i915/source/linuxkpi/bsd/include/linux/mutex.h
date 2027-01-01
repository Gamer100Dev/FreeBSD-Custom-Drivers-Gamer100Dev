/* SPDX-License-Identifier: MIT */
#ifndef DRM_FREEBSD_MUTEX_H
#define DRM_FREEBSD_MUTEX_H
#include_next <linux/mutex.h>
#ifdef DRM_NATIVE_FREEBSD
/* Preserve the shared sx and panic/debugger policy. Only a failed
 * acquisition needs the ioctl task's saved signal disposition. */
int drm_sx_interrupted(int);
static inline int
drm_sx_acquire(mutex_t *m)
{
	int error = sx_xlock_sig(&m->sx);

	return __predict_true(error == 0) ? 0 : drm_sx_interrupted(error);
}
#undef mutex_lock_interruptible
#undef mutex_lock_killable
#define mutex_lock_interruptible(m) (MUTEX_SKIP() ? 0 : drm_sx_acquire(m))
#define mutex_lock_killable(m) mutex_lock_interruptible(m)
#endif
#endif
