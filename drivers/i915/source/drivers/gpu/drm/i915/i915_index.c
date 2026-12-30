/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/bitstring.h>
#include <sys/tree.h>
#include <linux/err.h>
#include "i915_index.h"

static MALLOC_DEFINE(M_I915ID, "i915id", "i915 context and address space IDs");

struct i915_slot {
	RB_ENTRY(i915_slot) link;
	uint32_t id;
	void *value;	/* NULL reserves a handle during lazy context creation. */
};

static int
slot_cmp(struct i915_slot *a, struct i915_slot *b)
{
	return (a->id > b->id) - (a->id < b->id);
}

RB_GENERATE_STATIC(i915_slots, i915_slot, link, slot_cmp);

/* Firmware IDs have a fixed 16-bit namespace. Registration and ownership
 * differ during reset and ID stealing. Never infer one from the other.
 */
#define ID_COUNT 65535
struct i915_dense {
	bitstr_t bit_decl(live, ID_COUNT);
	bitstr_t bit_decl(owned, ID_COUNT);
	void *slot[ID_COUNT];
};

void
i915_idx_init_flags(struct i915_index *a, unsigned flags)
{
	mtx_init(&a->xa_lock, "i915 index", NULL, MTX_DEF | MTX_RECURSE);
	RB_INIT(&a->slots);
	a->minimum = (flags & XA_FLAGS_ALLOC1) != 0;
	a->first_free = a->minimum;
	a->dense = NULL;
}

int
i915_idx_reserve(struct i915_index *a, unsigned count)
{
	struct i915_dense *d;

	if (count != ID_COUNT)
		return -EINVAL;
	d = malloc(sizeof(*d), M_I915ID, M_WAITOK | M_ZERO);
	mtx_lock(&a->xa_lock);
	a->dense = d;
	mtx_unlock(&a->xa_lock);
	return 0;
}

void
i915_idx_unreserve(struct i915_index *a)
{
	struct i915_dense *d;

	mtx_lock(&a->xa_lock);
	d = a->dense;
	a->dense = NULL;
	mtx_unlock(&a->xa_lock);
	free(d, M_I915ID);
}

/* Caller holds submission_state.lock for both allocation and release. */
int
i915_id_get(struct i915_index *a, int start, int end)
{
	int id;

	if (start < 0 || start >= end || end > ID_COUNT)
		return -ENOSPC;
	bit_ffc_at(a->dense->owned, start, end, &id);
	if (id < 0)
		return -ENOSPC;
	bit_set(a->dense->owned, id);
	return id;
}

void
i915_id_put(struct i915_index *a, int id)
{
	KASSERT((unsigned)id < ID_COUNT && bit_test(a->dense->owned, id),
	    ("invalid GuC ID release %d", id));
	bit_clear(a->dense->owned, id);
}

void
i915_idx_publish(struct i915_index *a, uint32_t id, void *v)
{
	struct i915_dense *d = a->dense;

	mtx_assert(&a->xa_lock, MA_OWNED);
	if (id >= ID_COUNT || !d) {
		KASSERT(!v, ("invalid GuC ID publication %u", id));
		return;
	}
	d->slot[id] = v;
	if (v)
		bit_set(d->live, id);
	else
		bit_clear(d->live, id);
}

void
i915_idx_clear(struct i915_index *a)
{
	mtx_lock(&a->xa_lock);
	if (a->dense) {
		bzero(a->dense->live, sizeof(a->dense->live));
		bzero(a->dense->slot, sizeof(a->dense->slot));
	}
	mtx_unlock(&a->xa_lock);
}

static struct i915_slot *
lookup(struct i915_index *a, uint32_t id)
{
	struct i915_slot key = { .id = id };

	return RB_FIND(i915_slots, &a->slots, &key);
}

void *
i915_idx_load(struct i915_index *a, uint32_t id)
{
	struct i915_slot *s;
	void *v = NULL;

	mtx_lock(&a->xa_lock);
	if (a->dense) {
		if (id < ID_COUNT)
			v = a->dense->slot[id];
	} else if ((s = lookup(a, id)) != NULL)
		v = s->value;
	mtx_unlock(&a->xa_lock);
	return v;
}

/* Seek by key each time. The caller may drop the lock and erase the
 * current node in the loop body. ULONG_MAX is outside the ID space on amd64.
 */
void *
i915_idx_next(struct i915_index *a, unsigned long *cursor)
{
	unsigned long start = *cursor + 1;
	struct i915_slot key = { .id = start }, *s;
	void *v = NULL;
	int id;

	if (*cursor == UINT32_MAX)
		return NULL;
	mtx_lock(&a->xa_lock);
	if (a->dense) {
		if (start < ID_COUNT) {
			bit_ffs_at(a->dense->live, start, ID_COUNT, &id);
			if (id >= 0) {
				*cursor = id;
				v = a->dense->slot[id];
			}
		}
	} else {
		s = RB_NFIND(i915_slots, &a->slots, &key);
		while (s && !s->value)
			s = RB_NEXT(i915_slots, &a->slots, s);
		if (s) {
			*cursor = s->id;
			v = s->value;
		}
	}
	mtx_unlock(&a->xa_lock);
	return v;
}

void *
i915_idx_erase(struct i915_index *a, uint32_t id)
{
	struct i915_slot *s;
	void *v = NULL;

	mtx_lock(&a->xa_lock);
	if ((s = lookup(a, id)) != NULL) {
		RB_REMOVE(i915_slots, &a->slots, s);
		if (id >= a->minimum && id < a->first_free)
			a->first_free = id;
		v = s->value;
	}
	mtx_unlock(&a->xa_lock);
	free(s, M_I915ID);
	return v;
}

static struct i915_slot *
new_slot(int flags)
{
	return malloc(sizeof(struct i915_slot), M_I915ID,
	    flags & M_WAITOK ? M_WAITOK : M_NOWAIT | (flags & M_USE_RESERVE));
}

static void
insert_slot(struct i915_index *a, struct i915_slot *s, uint32_t id, void *v)
{
	s->id = id;
	s->value = v;
	RB_INSERT(i915_slots, &a->slots, s);
	if (id == a->first_free) {
		do {
			a->first_free++;
			s = RB_NEXT(i915_slots, &a->slots, s);
		} while (s && s->id == a->first_free);
	}
}

void *
i915_idx_store(struct i915_index *a, uint32_t id, void *v, int flags)
{
	struct i915_slot *s, *spare = NULL;
	void *old = NULL;

	mtx_lock(&a->xa_lock);
	s = lookup(a, id);
	if (!s) {
		mtx_unlock(&a->xa_lock);
		spare = new_slot(flags);
		if (!spare)
			return ERR_PTR(-ENOMEM);
		mtx_lock(&a->xa_lock);
		s = lookup(a, id);
	}
	if (s) {
		old = s->value;
		s->value = v;
	} else {
		insert_slot(a, spare, id, v);
		spare = NULL;
	}
	mtx_unlock(&a->xa_lock);
	free(spare, M_I915ID);
	return old;
}

int
i915_idx_alloc_cyclic_irq(struct i915_index *a, uint32_t *id, void *v,
    struct xa_limit lim, uint32_t *next, int flags)
{
	struct i915_slot *s = new_slot(flags);
	uint64_t first, n;
	int wrapped = 0;

	if (!s)
		return -ENOMEM;
	mtx_lock(&a->xa_lock);
	first = MAX(a->first_free, lim.min);
	n = next ? MAX(first, *next) : first;
	for (;;) {
		if (n > lim.max) {
			if (!next || wrapped || first >= *next) {
				mtx_unlock(&a->xa_lock);
				free(s, M_I915ID);
				return -EBUSY;
			}
			n = first;
			wrapped = 1;
		}
		if (!lookup(a, n))
			break;
		n++;
	}
	insert_slot(a, s, n, v);
	*id = n;
	if (next)
		*next = n + 1;
	mtx_unlock(&a->xa_lock);
	return wrapped;
}

/* Only after all users have drained. GuC reset uses clear instead. */
void
i915_idx_destroy(struct i915_index *a)
{
	struct i915_slot *s, *tmp;

	RB_FOREACH_SAFE(s, i915_slots, &a->slots, tmp) {
		RB_REMOVE(i915_slots, &a->slots, s);
		free(s, M_I915ID);
	}
	mtx_destroy(&a->xa_lock);
}

/* Sparse fallback for non-SHMEM, TTM and large objects. A run is inserted
 * only when advancing past its last page. [0, sg_idx) is always covered.
 * The iterator mutex serializes access, and unpin drains all readers.
 */
bool
i915_run_add(struct i915_slots *head, uint32_t base, void *sg)
{
	struct i915_slot *s = new_slot(M_NOWAIT);

	if (!s)
		return false;
	s->id = base;
	s->value = sg;
	if (RB_INSERT(i915_slots, head, s)) {
		free(s, M_I915ID);
		return false;
	}
	return true;
}

void *
i915_run_find(struct i915_slots *head, uint32_t page, unsigned *offset)
{
	struct i915_slot key = { .id = page };
	struct i915_slot *s = RB_NFIND(i915_slots, head, &key);

	if (!s)
		s = RB_MAX(i915_slots, head);
	else if (s->id != page)
		s = RB_PREV(i915_slots, head, s);
	KASSERT(s != NULL, ("unindexed page %u", page));
	*offset = page - s->id;
	return s->value;
}

void
i915_runs_clear(struct i915_slots *head)
{
	struct i915_slot *s, *next;

	RB_FOREACH_SAFE(s, i915_slots, head, next) {
		RB_REMOVE(i915_slots, head, s);
		free(s, M_I915ID);
	}
}

/* Embed the tree link in the existing LUT allocation. Writers and close
 * traversal hold lut_mutex. Fast readers only hold the index mutex while
 * copying the VMA pointer and still use RCU and tryget for its lifetime.
 */
static int
binding_cmp(struct i915_binding *a, struct i915_binding *b)
{
	return (a->handle > b->handle) - (a->handle < b->handle);
}
RB_GENERATE_STATIC(i915_binding_tree, i915_binding, link, binding_cmp);

int
i915_binding_add(struct i915_bindings *t, struct i915_binding *b,
    uint32_t handle, struct i915_vma *vma)
{
	struct i915_binding *old;

	b->handle = handle;
	b->vma = vma;
	mtx_lock(&t->lock);
	old = RB_INSERT(i915_binding_tree, &t->head, b);
	mtx_unlock(&t->lock);
	return old ? -EEXIST : 0;
}

struct i915_vma *
i915_binding_find(struct i915_bindings *t, uint32_t handle)
{
	struct i915_binding key = { .handle = handle }, *b;
	struct i915_vma *vma;

	mtx_lock(&t->lock);
	b = RB_FIND(i915_binding_tree, &t->head, &key);
	vma = b ? b->vma : NULL;
	mtx_unlock(&t->lock);
	return vma;
}

struct i915_vma *
i915_binding_remove(struct i915_bindings *t, uint32_t handle)
{
	struct i915_binding key = { .handle = handle }, *b;

	mtx_lock(&t->lock);
	b = RB_FIND(i915_binding_tree, &t->head, &key);
	if (b)
		RB_REMOVE(i915_binding_tree, &t->head, b);
	mtx_unlock(&t->lock);
	return b ? b->vma : NULL;
}

struct i915_binding *
i915_binding_next(struct i915_bindings *t, struct i915_binding *b)
{
	return b ? RB_NEXT(i915_binding_tree, &t->head, b) :
	    RB_MIN(i915_binding_tree, &t->head);
}
