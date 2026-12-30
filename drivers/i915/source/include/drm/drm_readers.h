/* SPDX-License-Identifier: MIT */
#ifndef DRM_READERS_H
#define DRM_READERS_H

#include <sys/param.h>
#include <sys/systm.h>
#include <sys/lock.h>
#include <sys/mutex.h>

/*
 * Sleepable guard for two synchronous grace-period users. The spin mutex
 * covers enrollment and handoff only. Nested readers can use different
 * generations and may block or migrate inside their protected sections.
 * Writers serialize generation changes, never excluding new readers from
 * other devices while waiting for the old generation to empty.
 */
struct drm_readers {
	struct mtx gate;
	unsigned long held[2];
	int active;
	bool draining;
};

static inline void
drm_readers_init(struct drm_readers *r)
{
	r->held[0] = r->held[1] = 0;
	r->active = 0;
	r->draining = false;
	mtx_init(&r->gate, "drm readers", NULL, MTX_SPIN);
}

/* Optional closure flag and enrollment share the same interlock. */
static inline int
drm_readers_enter(struct drm_readers *r, const bool *closed)
{
	int tag;

	mtx_lock_spin(&r->gate);
	if (closed && *closed) {
		tag = -1;
	} else {
		tag = r->active;
		KASSERT(r->held[tag] != ULONG_MAX, ("DRM reader overflow"));
		r->held[tag]++;
	}
	mtx_unlock_spin(&r->gate);
	return tag;
}

static inline void
drm_readers_exit(struct drm_readers *r, int tag)
{
	mtx_lock_spin(&r->gate);
	KASSERT((unsigned)tag < 2 && r->held[tag] != 0,
	    ("unbalanced DRM reader"));
	if (--r->held[tag] == 0 && r->draining && tag != r->active)
		wakeup(&r->held[tag]);
	mtx_unlock_spin(&r->gate);
}

static inline void
drm_readers_drain(struct drm_readers *r, bool *closed)
{
	int old;

	mtx_lock_spin(&r->gate);
	if (closed)
		*closed = true;
	while (r->draining)
		msleep_spin(&r->draining, &r->gate, "drmserial", 0);
	r->draining = true;
	old = r->active;
	r->active ^= 1;
	while (r->held[old] != 0)
		msleep_spin(&r->held[old], &r->gate, "drmdrain", 0);
	r->draining = false;
	wakeup(&r->draining);
	mtx_unlock_spin(&r->gate);
}

/* The owner must close all entry points and stop writers before finalizing. */
static inline void
drm_readers_fini(struct drm_readers *r)
{
	drm_readers_drain(r, NULL);
	mtx_destroy(&r->gate);
}
#endif
