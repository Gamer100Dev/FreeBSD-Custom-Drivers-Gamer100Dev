/* SPDX-License-Identifier: MIT */
#ifndef I915_CPU_ARRAY_H
#define I915_CPU_ARRAY_H

/* CPU-only metadata. No physical contiguity or DMA address is required.
 * Callers grow in sleepable context. Free may run in a critical section.
 */
#ifdef __FreeBSD__
void *i915_cpu_grow(void *, size_t);
void i915_cpu_free(void *);
#else
#define i915_cpu_grow(ptr, size) krealloc(ptr, size, GFP_KERNEL)
#define i915_cpu_free(ptr) kfree(ptr)
#endif

#endif
