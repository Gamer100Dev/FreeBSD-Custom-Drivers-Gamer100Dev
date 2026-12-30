/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright © 2014-2016 Intel Corporation
 */

#include <linux/highmem.h>
#include <linux/shmem_fs.h>
#include <linux/swap.h>

#include <drm/drm_cache.h>

#include "gt/intel_gt.h"
#ifdef __FreeBSD__
#include "gt/shmem_utils.h"
#endif
#include "i915_drv.h"
#include "i915_gem_object.h"
#include "i915_gem_object_frontbuffer.h"
#include "i915_gem_region.h"
#include "i915_gem_tiling.h"
#include "i915_scatterlist.h"

#if defined(__FreeBSD__) && defined(__amd64__)
#include <linux/dma-private.h>
#ifdef __FreeBSD__
MALLOC_DECLARE(M_I915VM);
#endif
/* Physical GEM owns the contiguous allocation and the busdma mapping
 * together. Never infer the device address from the CPU mapping. */
static void
physical_map_drop(struct linux_dma_priv *p, bus_dmamap_t map)
{
	bus_dmamap_unload(p->dmat_coherent, map);
	mtx_lock(&p->lock);
	bus_dmamap_destroy(p->dmat_coherent, map);
	mtx_unlock(&p->lock);
}

static void *
physical_map_create(struct linux_dma_priv *p, size_t size,
    bus_dmamap_t *map, dma_addr_t *dma)
{
	bus_dma_segment_t segment;
	int error, last = -1;
	void *ptr;

	if (!p || !p->dmat_coherent || !size)
		return NULL;
	ptr = kmem_alloc_contig(size, M_WAITOK | M_ZERO, 0,
	    p->dma_coherent_mask, size, 0, VM_MEMATTR_DEFAULT);
	if (!ptr)
		return NULL;
	mtx_lock(&p->lock);
	error = bus_dmamap_create(p->dmat_coherent, BUS_DMA_NOWAIT, map);
	mtx_unlock(&p->lock);
	if (error)
		goto fail;
	error = _bus_dmamap_load_phys(p->dmat_coherent, *map, vtophys(ptr),
	    size, BUS_DMA_NOWAIT, &segment, &last);
	if (error || last != 0 || segment.ds_len != size ||
	    segment.ds_addr > p->dma_coherent_mask ||
	    size - 1 > p->dma_coherent_mask - segment.ds_addr ||
	    (segment.ds_addr & (size - 1))) {
		physical_map_drop(p, *map);
		goto fail;
	}
	*dma = segment.ds_addr;
	return ptr;
fail:
	kmem_free(ptr, size);
	return NULL;
}
#endif

/* Abuse scatterlist to store pointer instead of struct page. */
static inline void __set_phys_vaddr(struct scatterlist *sg, void *vaddr)
{
	sg_assign_page(sg, (struct page *)vaddr);
}

static inline void *__get_phys_vaddr(struct scatterlist *sg)
{
	return (void *)sg_page(sg);
}

#if defined(__FreeBSD__) && defined(__amd64__)
/* Keep the coherent DMA allocation and both cache flushes. A failed
 * destination must not shift later data onto the next backing page. */
static int fb_phys_copy(vm_object_t mapping, void *base, size_t count,
			bool to_shmem, bool accessed)
{
	vm_page_t pages[16];
	size_t at = 0;
	int error = 0;

	while (at < count) {
		unsigned int need = MIN(count - at, ARRAY_SIZE(pages));
		unsigned int got = i915_shmem_grab(mapping, at, pages, need);

		for (unsigned int i = 0; i < got; i++) {
			void *dma = base + ptoa(at + i);
			void *data = (void *)PHYS_TO_DMAP(VM_PAGE_TO_PHYS(pages[i]));

			if (to_shmem) {
				drm_clflush_virt_range(dma, PAGE_SIZE);
				memcpy(data, dma, PAGE_SIZE);
			} else {
				memcpy(dma, data, PAGE_SIZE);
				drm_clflush_virt_range(dma, PAGE_SIZE);
			}
		}
		if (to_shmem && got)
			VM_OBJECT_WLOCK(mapping);
		for (unsigned int i = 0; i < got; i++) {
			if (to_shmem)
				vm_page_dirty(pages[i]);
			if (accessed)
				vm_page_reference(pages[i]);
			vm_page_unwire(pages[i], PQ_ACTIVE);
		}
		if (to_shmem && got)
			VM_OBJECT_WUNLOCK(mapping);
		at += got;
		if (got < need) {
			if (!to_shmem)
				return -ENOMEM;
			error = -EIO;
			at++;
		}
	}
	return error;
}
#endif

static int i915_gem_object_get_pages_phys(struct drm_i915_gem_object *obj)
{
#ifdef __FreeBSD__
	vm_object_t mapping = obj->base.backing;
#else
	struct address_space *mapping = obj->base.filp->f_mapping;
#endif
	struct drm_i915_private *i915 = to_i915(obj->base.dev);
	struct scatterlist *sg;
	struct sg_table *st;
	dma_addr_t dma;
	void *vaddr;
#if !defined(__FreeBSD__) || !defined(__amd64__)
	void *dst;
	int i;
#endif

	/* Contiguous chunk, with a single scatterlist element */
	if (overflows_type(obj->base.size, sg->length))
		return -E2BIG;

	if (GEM_WARN_ON(i915_gem_object_needs_bit17_swizzle(obj)))
		return -EINVAL;

	/*
	 * Always aligning to the object size, allows a single allocation
	 * to handle all possible callers, and given typical object sizes,
	 * the alignment of the buddy allocation will naturally match.
	 */
#if defined(__FreeBSD__) && defined(__amd64__)
	struct linux_dma_priv *owner = obj->base.dev->dev->dma_priv;
	bus_dmamap_t map;
	size_t alloc_size = roundup_pow_of_two(obj->base.size);

	vaddr = physical_map_create(owner, alloc_size, &map, &dma);
#else
	vaddr = dma_alloc_coherent(obj->base.dev->dev,
				   roundup_pow_of_two(obj->base.size),
				   &dma, GFP_KERNEL);
#endif
	if (!vaddr)
		return -ENOMEM;

#ifdef __FreeBSD__
	st = malloc(sizeof(*st), M_I915VM, M_WAITOK);
#else
	st = kmalloc(sizeof(*st), GFP_KERNEL);
#endif
	if (!st)
		goto err_pci;

	if (sg_alloc_table(st, 1, GFP_KERNEL))
		goto err_st;

	sg = st->sgl;
	sg->offset = 0;
	sg->length = obj->base.size;

	__set_phys_vaddr(sg, vaddr);
	sg_dma_address(sg) = dma;
	sg_dma_len(sg) = obj->base.size;

#if defined(__FreeBSD__) && defined(__amd64__)
	if (fb_phys_copy(mapping, vaddr, atop(obj->base.size), false, false)) {
		sg_free_table(st);
		goto err_st;
	}
#else
	dst = vaddr;
	for (i = 0; i < obj->base.size / PAGE_SIZE; i++) {
		struct page *page;

		page = shmem_read_mapping_page(mapping, i);
		if (IS_ERR(page))
			goto err_st;

		memcpy_from_page(dst, page, 0, PAGE_SIZE);
		drm_clflush_virt_range(dst, PAGE_SIZE);

		put_page(page);
		dst += PAGE_SIZE;
	}
#endif

#if defined(__FreeBSD__) && defined(__amd64__)
	sg->dma_map = map;
	bus_dmamap_sync(owner->dmat_coherent, map,
	    BUS_DMASYNC_PREREAD | BUS_DMASYNC_PREWRITE);
#endif
	intel_gt_chipset_flush(to_gt(i915));

	/* We're no longer struct page backed */
	obj->mem_flags &= ~I915_BO_FLAG_STRUCT_PAGE;
	__i915_gem_object_set_pages(obj, st);

	return 0;

err_st:
#ifdef __FreeBSD__
	free(st, M_I915VM);
#else
	kfree(st);
#endif
err_pci:
#if defined(__FreeBSD__) && defined(__amd64__)
	physical_map_drop(owner, map);
	kmem_free(vaddr, alloc_size);
#else
	dma_free_coherent(obj->base.dev->dev,
			  roundup_pow_of_two(obj->base.size),
			  vaddr, dma);
#endif
	return -ENOMEM;
}

void
i915_gem_object_put_pages_phys(struct drm_i915_gem_object *obj,
			       struct sg_table *pages)
{
#if defined(__FreeBSD__) && defined(__amd64__)
	struct linux_dma_priv *owner = obj->base.dev->dev->dma_priv;
	bus_dmamap_t map = pages->sgl->dma_map;
	bus_dmamap_sync(owner->dmat_coherent, map,
	    BUS_DMASYNC_POSTREAD | BUS_DMASYNC_POSTWRITE);
#else
	dma_addr_t dma = sg_dma_address(pages->sgl);
#endif
	void *vaddr = __get_phys_vaddr(pages->sgl);

	__i915_gem_object_release_shmem(obj, pages, false);

	if (obj->mm.dirty) {
#ifdef __FreeBSD__
		vm_object_t mapping = obj->base.backing;
#else
		struct address_space *mapping = obj->base.filp->f_mapping;
#endif
#if defined(__FreeBSD__) && defined(__amd64__)
		if (fb_phys_copy(mapping, vaddr, atop(obj->base.size), true,
				 obj->mm.madv == I915_MADV_WILLNEED))
			drm_err(obj->base.dev, "GEM physical writeback incomplete\n");
#else
		void *src = vaddr;
		int i;

		for (i = 0; i < obj->base.size / PAGE_SIZE; i++) {
			struct page *page;

			page = shmem_read_mapping_page(mapping, i);
			if (IS_ERR(page))
				continue;

			drm_clflush_virt_range(src, PAGE_SIZE);
			memcpy_to_page(page, 0, src, PAGE_SIZE);

			set_page_dirty(page);
			if (obj->mm.madv == I915_MADV_WILLNEED)
				mark_page_accessed(page);
			put_page(page);

			src += PAGE_SIZE;
		}
#endif
		obj->mm.dirty = false;
	}

	sg_free_table(pages);
#ifdef __FreeBSD__
	free(pages, M_I915VM);
#else
	kfree(pages);
#endif

#if defined(__FreeBSD__) && defined(__amd64__)
	physical_map_drop(owner, map);
	kmem_free(vaddr, roundup_pow_of_two(obj->base.size));
#else
	dma_free_coherent(obj->base.dev->dev,
			  roundup_pow_of_two(obj->base.size),
			  vaddr, dma);
#endif
}

int i915_gem_object_pwrite_phys(struct drm_i915_gem_object *obj,
				const struct drm_i915_gem_pwrite *args)
{
	void *vaddr = __get_phys_vaddr(obj->mm.pages->sgl) + args->offset;
	char __user *user_data = u64_to_user_ptr(args->data_ptr);
	struct drm_i915_private *i915 = to_i915(obj->base.dev);
	int err;

	err = i915_gem_object_wait(obj,
				   I915_WAIT_INTERRUPTIBLE |
				   I915_WAIT_ALL,
				   MAX_SCHEDULE_TIMEOUT);
	if (err)
		return err;

	/*
	 * We manually control the domain here and pretend that it
	 * remains coherent i.e. in the GTT domain, like shmem_pwrite.
	 */
	i915_gem_object_invalidate_frontbuffer(obj, ORIGIN_CPU);

	if (copy_from_user(vaddr, user_data, args->size))
		return -EFAULT;

	drm_clflush_virt_range(vaddr, args->size);
	intel_gt_chipset_flush(to_gt(i915));

	i915_gem_object_flush_frontbuffer(obj, ORIGIN_CPU);
	return 0;
}

int i915_gem_object_pread_phys(struct drm_i915_gem_object *obj,
			       const struct drm_i915_gem_pread *args)
{
	void *vaddr = __get_phys_vaddr(obj->mm.pages->sgl) + args->offset;
	char __user *user_data = u64_to_user_ptr(args->data_ptr);
	int err;

	err = i915_gem_object_wait(obj,
				   I915_WAIT_INTERRUPTIBLE,
				   MAX_SCHEDULE_TIMEOUT);
	if (err)
		return err;

	drm_clflush_virt_range(vaddr, args->size);
	if (copy_to_user(user_data, vaddr, args->size))
		return -EFAULT;

	return 0;
}

static int i915_gem_object_shmem_to_phys(struct drm_i915_gem_object *obj)
{
	struct sg_table *pages;
	int err;

	pages = __i915_gem_object_unset_pages(obj);

	err = i915_gem_object_get_pages_phys(obj);
	if (err)
		goto err_xfer;

	/* Perma-pin (until release) the physical set of pages */
	__i915_gem_object_pin_pages(obj);

	if (!IS_ERR_OR_NULL(pages))
		i915_gem_object_put_pages_shmem(obj, pages);

	i915_gem_object_release_memory_region(obj);
	return 0;

err_xfer:
	if (!IS_ERR_OR_NULL(pages))
		__i915_gem_object_set_pages(obj, pages);
	return err;
}

int i915_gem_object_attach_phys(struct drm_i915_gem_object *obj, int align)
{
	int err;

	assert_object_held(obj);

	if (align > obj->base.size)
		return -EINVAL;

	if (!i915_gem_object_is_shmem(obj))
		return -EINVAL;

	if (!i915_gem_object_has_struct_page(obj))
		return 0;

	err = i915_gem_object_unbind(obj, I915_GEM_OBJECT_UNBIND_ACTIVE);
	if (err)
		return err;

	if (obj->mm.madv != I915_MADV_WILLNEED)
		return -EFAULT;

	if (i915_gem_object_has_tiling_quirk(obj))
		return -EFAULT;

	if (obj->mm.mapping || i915_gem_object_has_pinned_pages(obj))
		return -EBUSY;

	if (unlikely(obj->mm.madv != I915_MADV_WILLNEED)) {
		drm_dbg(obj->base.dev,
			"Attempting to obtain a purgeable object\n");
		return -EFAULT;
	}

	return i915_gem_object_shmem_to_phys(obj);
}

#if IS_ENABLED(CONFIG_DRM_I915_SELFTEST)
#include "selftests/i915_gem_phys.c"
#endif
