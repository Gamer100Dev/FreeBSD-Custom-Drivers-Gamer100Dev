/* SPDX-License-Identifier: MIT */
#ifndef I915_RCU_ZONE_H
#define I915_RCU_ZONE_H

#include <linux/slab.h>
#ifdef __FreeBSD__
#include <linux/rcupdate.h>
#include <vm/uma.h>

/*
 * Each zone has its own return callback. Keep the RCU link outside the
 * payload so readers can still inspect the entire object until grace.
 * The zone stays published until producers stop and callbacks drain.
 */
#define I915_RCU_ZONE(id, type, initfn)                                 \
static uma_zone_t id;                                                   \
struct id##_item { struct type object; struct rcu_head link; };         \
static void id##_return(struct rcu_head *head)                          \
{                                                                       \
	uma_zfree(id, container_of(head, struct id##_item, link));       \
}                                                                       \
static inline void id##_free(struct type *obj)                          \
{                                                                       \
	struct id##_item *item = container_of(obj, struct id##_item, object); \
	call_rcu(&item->link, id##_return);                             \
}                                                                       \
static inline struct type *id##_alloc(gfp_t flags)                      \
{                                                                       \
	struct type *obj = uma_zalloc(id, linux_check_m_flags(flags));   \
	void (*ctor)(void *) = initfn;                                  \
	if (obj && ctor)                                                \
		ctor(obj);                                               \
	return obj;                                                     \
}                                                                       \
static void id##_create(void)                                           \
{                                                                       \
	id = uma_zcreate(#type, sizeof(struct id##_item), NULL, NULL,    \
			 NULL, NULL, UMA_ALIGN_CACHE, UMA_ZONE_ZINIT);   \
}                                                                       \
static void id##_destroy(void)                                          \
{                                                                       \
	rcu_barrier();                                                   \
	uma_zdestroy(id);                                                \
	id = NULL;                                                       \
}
#else
#define I915_RCU_ZONE(id, type, initfn)                                 \
static struct kmem_cache *id;                                           \
static inline void id##_free(struct type *obj)                          \
{ kmem_cache_free(id, obj); }                                           \
static inline struct type *id##_alloc(gfp_t flags)                      \
{ return kmem_cache_alloc(id, flags); }                                 \
static void id##_create(void)                                           \
{                                                                       \
	id = kmem_cache_create(#type, sizeof(struct type),               \
		__alignof__(struct type), SLAB_HWCACHE_ALIGN |           \
		SLAB_TYPESAFE_BY_RCU | SLAB_RECLAIM_ACCOUNT, initfn);    \
}                                                                       \
static void id##_destroy(void)                                          \
{ kmem_cache_destroy(id); }
#endif
#endif
