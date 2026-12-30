/* SPDX-License-Identifier: MIT */
#ifndef I915_FREEBSD_INDEX_H
#define I915_FREEBSD_INDEX_H

#define FB_VM_HEAD 3
#define FB_VM_MORE 95
#define FB_STRIDE 32

struct fb_anchor {
	struct scatterlist *sg;
	unsigned int first;
};

struct fb_pages {
	struct sg_table table;
	/* Last slot of each block is reserved for an SG chain link. */
	struct scatterlist head[FB_VM_HEAD + 1];
	/* Immutable once published. A pages pin or the object lock covers
	 * both lookup and use. DMA lengths may differ from physical runs.
	 */
	volatile uintptr_t index[2];
};

MALLOC_DECLARE(M_I915VM);
#endif
