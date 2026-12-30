/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <drm/drm_handles.h>
#include <linux/err.h>

static MALLOC_DEFINE(M_DRMID, "drmid", "DRM object and file handles");
struct drm_handle {
	RB_ENTRY(drm_handle) link;
	unsigned id;
	void *ptr;
};

static int
compare_handles(struct drm_handle *a, struct drm_handle *b)
{
	return (a->id > b->id) - (a->id < b->id);
}

#ifdef RB_ROOT
#undef RB_ROOT
#define RB_ROOT(h) ((h)->rbh_root)
#endif
RB_GENERATE_STATIC(drm_handle_tree, drm_handle, link, compare_handles);

void
drm_handles_init(struct drm_handles *t)
{
	RB_INIT(&t->tree);
	t->hint = 1;
	mtx_init(&t->lock, "DRM handles", NULL, MTX_DEF | MTX_RECURSE);
}

void
drm_handles_destroy(struct drm_handles *t)
{
	struct drm_handle *h, *next;

	RB_FOREACH_SAFE(h, drm_handle_tree, &t->tree, next) {
		RB_REMOVE(drm_handle_tree, &t->tree, h);
		free(h, M_DRMID);
	}
	mtx_destroy(&t->lock);
}

/* Reserve exactly one link before taking the file spinlock. The caller
 * transfers ownership even on namespace exhaustion. */
struct drm_handle *
drm_handle_prepare(void)
{
	return malloc(sizeof(struct drm_handle), M_DRMID, M_WAITOK);
}

int
drm_handle_commit(struct drm_handles *t, void *ptr, unsigned start,
    unsigned end, struct drm_handle *h)
{
	struct drm_handle key, *it;
	unsigned id;

	if (h == NULL)
		return -ENOMEM;
	mtx_lock(&t->lock);
	id = start == 1 ? t->hint : start;
	key.id = id;
	it = RB_NFIND(drm_handle_tree, &t->tree, &key);
	while (it && it->id == id) {
		++id;
		it = RB_NEXT(drm_handle_tree, &t->tree, it);
	}
	if (id > INT_MAX || (end && id >= end)) {
		mtx_unlock(&t->lock);
		free(h, M_DRMID);
		return -ENOSPC;
	}
	h->id = id;
	h->ptr = ptr;
	RB_INSERT(drm_handle_tree, &t->tree, h);
	if (start == 1)
		t->hint = id + 1;
	mtx_unlock(&t->lock);
	return (int)id;
}

int
drm_handle_alloc(struct drm_handles *t, void *ptr, unsigned start,
    unsigned end, int flags)
{
	return drm_handle_commit(t, ptr, start, end,
	    malloc(sizeof(struct drm_handle), M_DRMID,
	    (flags & M_WAITOK) ? M_WAITOK : M_NOWAIT));
}

static struct drm_handle *
lookup(struct drm_handles *t, unsigned id)
{
	struct drm_handle key = { .id = id };
	return RB_FIND(drm_handle_tree, &t->tree, &key);
}

void *
drm_handle_find(struct drm_handles *t, unsigned id)
{
	struct drm_handle *h;
	void *value;

	mtx_lock(&t->lock);
	h = lookup(t, id);
	value = h ? h->ptr : NULL;
	mtx_unlock(&t->lock);
	return value;
}

void *
drm_handle_remove(struct drm_handles *t, unsigned id)
{
	struct drm_handle *h;
	void *old = NULL;

	mtx_lock(&t->lock);
	h = lookup(t, id);
	if (h) {
		RB_REMOVE(drm_handle_tree, &t->tree, h);
		if (id && id < t->hint)
			t->hint = id;
		old = h->ptr;
	}
	mtx_unlock(&t->lock);
	free(h, M_DRMID);
	return old;
}

void *
drm_handle_replace(struct drm_handles *t, void *ptr, unsigned id)
{
	struct drm_handle *h;
	void *old = ERR_PTR(-ENOENT);

	mtx_lock(&t->lock);
	h = lookup(t, id);
	if (h) {
		old = h->ptr;
		h->ptr = ptr;
	}
	mtx_unlock(&t->lock);
	return old;
}

void *
drm_handle_next(struct drm_handles *t, int *cursor)
{
	struct drm_handle key = { .id = *cursor }, *h;
	void *value = NULL;

	/* Optional perf domains may be uninitialized on this platform. */
	if (*cursor < 0 || !mtx_initialized(&t->lock))
		return NULL;
	mtx_lock(&t->lock);
	h = RB_NFIND(drm_handle_tree, &t->tree, &key);
	while (h && !h->ptr)
		h = RB_NEXT(drm_handle_tree, &t->tree, h);
	if (h) {
		*cursor = h->id;
		value = h->ptr;
	}
	mtx_unlock(&t->lock);
	return value;
}

int
drm_handle_walk(struct drm_handles *t, int (*fn)(int, void *, void *), void *arg)
{
	int id, error;
	void *ptr;

	drm_handle_each(t, ptr, id) {
		error = fn(id, ptr, arg);
		if (error)
			return error;
	}
	return 0;
}
