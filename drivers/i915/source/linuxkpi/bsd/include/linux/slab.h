/* SPDX-License-Identifier: MIT */
#ifndef DRM_BSD_ALLOC_H
#define DRM_BSD_ALLOC_H
#include_next <linux/slab.h>
#include <sys/proc.h>
#include <drm/drm_heap.h>
#ifdef DRM_USE_JOBS
/* Keep one lifetime for graphics buffers exchanged across graphics modules.
 * Native small allocations avoid the indirect FPU-safe execution trampoline.
 * No graphics allocation is valid inside a non-sleepable SIMD section. */
void drm_release_batch(const void *);
static inline void *
drm_alloc_items(size_t count, size_t width, gfp_t policy)
{
	size_t bytes;
	int flags = policy & (M_NOWAIT | M_WAITOK | M_ZERO | M_USE_RESERVE);

	/* PAGE_MASK can be the page base mask or the offset mask
	 * depending on include order. Reserve only the rounding slack. */
	if (__builtin_mul_overflow(count, width, &bytes) ||
	    bytes > SIZE_MAX - ((size_t)PAGE_SIZE - 1))
		return NULL;
	if (!(flags & M_WAITOK) || (flags & M_NOWAIT) ||
	    __predict_false(curthread->td_critnest != 0))
		flags = (flags & ~M_WAITOK) | M_NOWAIT;
	bytes = MAX(bytes, sizeof(void *));
	if (__predict_true(bytes <= PAGE_SIZE))
		return malloc(bytes, M_DRMHEAP, flags);
	return contigmalloc(bytes, M_DRMHEAP, flags, 0, ~(vm_paddr_t)0,
	    PAGE_SIZE, 0);
}
#define kmalloc(n,f) drm_alloc_items(1,(n),(f))
#define kmalloc_array(n,z,f) drm_alloc_items((n),(z),(f))
#define kcalloc(n,z,f) drm_alloc_items((n),(z),(f) | M_ZERO)
#define kfree(p) drm_release_batch(p)
#endif
#endif
