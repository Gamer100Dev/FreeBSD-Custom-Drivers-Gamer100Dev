/* SPDX-License-Identifier: MIT */
#ifndef I915_ZONE_H
#define I915_ZONE_H

/* Only constructor-free, ordinary caches. Objects needing a grace period
 * before reuse must finish that protocol before reaching this interface.
 */
#ifdef __FreeBSD__
#include <sys/taskqueue.h>
#include <vm/uma.h>

struct i915_zone {
	uma_zone_t zone;
	uintptr_t pending;
	struct task reap;
};
extern struct taskqueue *i915_reap_queue;
int i915_px_init(void);
void i915_px_fini(void);
struct i915_zone *i915_zone_new(const char *, size_t, int);
void i915_zone_destroy(struct i915_zone *);

#define I915_ZONE(type, aligned) i915_zone_new("i915_" #type, \
	sizeof(struct type), (aligned) ? UMA_ALIGN_CACHE : __alignof__(struct type) - 1)
#define i915_zone_alloc(z) uma_zalloc((z)->zone, M_WAITOK)
#define i915_zone_zero(z) uma_zalloc((z)->zone, M_WAITOK | M_ZERO)
#define i915_zone_try(z) uma_zalloc((z)->zone, M_NOWAIT | M_USE_RESERVE)

static inline void i915_zone_free(struct i915_zone *z, void *item)
{
	uintptr_t head;

	if (!item)
		return;
	if (curthread->td_critnest == 0) {
		uma_zfree(z->zone, item);
		return;
	}
	/* An object cannot be observed again until the consumer owns it.
	 * Only the empty-to-nonempty transition needs to wake a worker.
	 */
	head = atomic_load_acq_ptr(&z->pending);
	do {
		*(uintptr_t *)item = head;
	} while (!atomic_fcmpset_rel_ptr(&z->pending, &head, (uintptr_t)item));
	if (!head)
		taskqueue_enqueue(i915_reap_queue, &z->reap);
}
#else
#define i915_zone kmem_cache
#define I915_ZONE(type, aligned) KMEM_CACHE(type, (aligned) ? SLAB_HWCACHE_ALIGN : 0)
#define i915_zone_alloc(z) kmem_cache_alloc(z, GFP_KERNEL)
#define i915_zone_zero(z) kmem_cache_zalloc(z, GFP_KERNEL)
#define i915_zone_try(z) kmem_cache_alloc(z, GFP_ATOMIC)
#define i915_zone_free kmem_cache_free
#define i915_zone_destroy kmem_cache_destroy
#endif
#endif
