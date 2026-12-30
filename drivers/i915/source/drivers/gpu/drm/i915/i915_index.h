/* SPDX-License-Identifier: MIT */
#ifndef I915_INDEX_H
#define I915_INDEX_H
#include <linux/xarray.h>
#ifdef __FreeBSD__
#include <sys/tree.h>

struct i915_vma;
struct i915_binding {
	RB_ENTRY(i915_binding) link;
	uint32_t handle;
	struct i915_vma *vma;
};

struct i915_bindings {
	struct mtx lock;
	RB_HEAD(i915_binding_tree, i915_binding) head;
};

int i915_binding_add(struct i915_bindings *, struct i915_binding *,
    uint32_t, struct i915_vma *);
struct i915_vma *i915_binding_find(struct i915_bindings *, uint32_t);
struct i915_vma *i915_binding_remove(struct i915_bindings *, uint32_t);
struct i915_binding *i915_binding_next(struct i915_bindings *,
    struct i915_binding *);

RB_HEAD(i915_slots, i915_slot);
void i915_runs_clear(struct i915_slots *);
bool i915_run_add(struct i915_slots *, uint32_t, void *);
void *i915_run_find(struct i915_slots *, uint32_t, unsigned *);

struct i915_index {
	struct mtx xa_lock;
	struct i915_slots slots;
	uint64_t first_free;
	uint32_t minimum;
	struct i915_dense *dense;
};

void i915_idx_init_flags(struct i915_index *, unsigned);
void i915_idx_destroy(struct i915_index *);
void *i915_idx_load(struct i915_index *, uint32_t);
void *i915_idx_erase(struct i915_index *, uint32_t);
void *i915_idx_next(struct i915_index *, unsigned long *);
void *i915_idx_store(struct i915_index *, uint32_t, void *, int);
int i915_idx_alloc_cyclic_irq(struct i915_index *, uint32_t *, void *,
    struct xa_limit, uint32_t *, int);
#define i915_idx_alloc(a, id, v, lim, gfp) \
	i915_idx_alloc_cyclic_irq(a, id, v, lim, NULL, gfp)
#define i915_idx_for_each(a, i, v) \
	for ((i) = ULONG_MAX; ((v) = i915_idx_next(a, &(i))) != NULL; )
int i915_idx_reserve(struct i915_index *, unsigned);
void i915_idx_unreserve(struct i915_index *);
void i915_idx_clear(struct i915_index *);
void i915_idx_publish(struct i915_index *, uint32_t, void *);
int i915_id_get(struct i915_index *, int, int);
void i915_id_put(struct i915_index *, int);
#else
#define i915_index xarray
#define i915_idx_init_flags xa_init_flags
#define i915_idx_destroy xa_destroy
#define i915_idx_load xa_load
#define i915_idx_store xa_store
#define i915_idx_erase xa_erase
#define i915_idx_alloc xa_alloc
#define i915_idx_alloc_cyclic_irq xa_alloc_cyclic_irq
#define i915_idx_for_each xa_for_each
#define i915_idx_clear xa_destroy
#endif
#endif
