/* SPDX-License-Identifier: BSD-2-Clause */
/* Physical framebuffer ownership is shared across bus implementations.
 * All ranges are inclusive so an extent ending at UINT64_MAX is valid. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/sx.h>
#include <sys/module.h>
#include <sys/bus.h>
#include <sys/mutex.h>
#include "fb_range.h"
static TAILQ_HEAD(, fb_claim) claims = TAILQ_HEAD_INITIALIZER(claims);
static struct sx range_lock;
SX_SYSINIT(fbrange, &range_lock, "framebuffer ownership");
MODULE_VERSION(fb_range, 1);

int
fb_claim_insert(struct fb_claim *c, uint64_t start, uint64_t size,
    device_t owner)
{
	struct fb_claim *p;
	uint64_t last;

	if (!owner || !size || size - 1 > UINT64_MAX - start)
		return EINVAL;
	last = start + (size - 1);
	sx_xlock(&range_lock);
	TAILQ_FOREACH(p, &claims, link) {
		if (p->start > last)
			break;
		if (p->last >= start) {
			sx_xunlock(&range_lock);
			return EBUSY;
		}
	}
	c->owner = owner;
	c->released = NULL;
	c->start = start;
	c->last = last;
	if (p)
		TAILQ_INSERT_BEFORE(p, c, link);
	else
		TAILQ_INSERT_TAIL(&claims, c, link);
	sx_xunlock(&range_lock);
	return 0;
}

void
fb_claim_release(struct fb_claim *c)
{
	sx_xlock(&range_lock);
	if (c->owner) {
		TAILQ_REMOVE(&claims, c, link);
		if (c->released)
			*c->released = true;
		c->owner = NULL;
	}
	sx_xunlock(&range_lock);
}

int
fb_evict_range(uint64_t start, uint64_t size)
{
	struct fb_claim *p;
	device_t owner;
	bool nested, released;
	int error = 0;

	if (!size || size - 1 > UINT64_MAX - start)
		return EINVAL;
	nested = mtx_owned(bus_topo_mtx());
	if (!nested)
		bus_topo_lock();
	sx_xlock(&range_lock);
	for (;;) {
		TAILQ_FOREACH(p, &claims, link)
			if (p->last >= start)
				break;
		if (!p || p->start > start + (size - 1))
			break;
		if (p->released) {
			error = EBUSY;
			break;
		}
		/* Preserve exclusive ownership across detach, including
		 * failure. The owner's cleanup may free the claim itself. */
		owner = p->owner;
		released = false;
		p->released = &released;
		sx_xunlock(&range_lock);
		error = device_detach(owner);
		sx_xlock(&range_lock);
		if (!released) {
			p->released = NULL;
			if (!error) {
				TAILQ_REMOVE(&claims, p, link);
				p->owner = NULL;
			}
		}
		if (error)
			break;
	}
	sx_xunlock(&range_lock);
	if (!nested)
		bus_topo_unlock();
	return error;
}
