/* SPDX-License-Identifier: MIT */
#ifndef I915_APERTURE_H
#define I915_APERTURE_H
#include <linux/io-mapping.h>
#include <vm/pmap.h>

/* The aperture owns its exact mapping extent. No global address registry
 * is needed. This is a CPU BAR mapping, never a streaming DMA address. */
static inline bool
i915_aperture_open(struct io_mapping *map, vm_paddr_t base, vm_size_t size)
{
	if (!size || base > UINT64_MAX - size)
		return false;
	map->attr = VM_MEMATTR_WRITE_COMBINING;
	map->mem = pmap_mapdev_attr(base, size, map->attr);
	if (!map->mem) {
		map->size = 0;
		return false;
	}
	map->base = base;
	map->size = size;
	return true;
}

static inline void
i915_aperture_close(struct io_mapping *map)
{
	if (map->mem)
		pmap_unmapdev(map->mem, map->size);
	map->mem = NULL;
	map->size = 0;
}
#endif
