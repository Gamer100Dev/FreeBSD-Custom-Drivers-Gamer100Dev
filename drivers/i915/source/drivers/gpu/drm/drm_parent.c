/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/malloc.h>
#include <sys/proc.h>
#include <sys/sched.h>
#include <linux/device.h>
#include <drm/drm_parent.h>
#include "../../../reclaim/fb_parent.h"
#undef malloc

static MALLOC_DEFINE(M_DRMPARENT, "drmparent", "Graphics parent rollback");

/* Preserve global LIFO ordering with resources owned by the parent bus.
 * Every registered record is consumed once, including probe failure. */
int
drm_parent_rollback(struct device *parent, void (*undo)(void *), void *arg)
{
	struct devres *r;

	r = malloc(sizeof(*r), M_DRMPARENT, M_NOWAIT | M_ZERO);
	if (!r) {
		undo(arg);
		return -ENOMEM;
	}
	r->type = M_DRMPARENT;
	r->arg = arg;
	r->undo = undo;
	mtx_lock(&parent->devres_lock);
	sched_pin();
	list_add(&r->entry, &parent->devres_head);
	sched_unpin();
	mtx_unlock(&parent->devres_lock);
	return 0;
}
