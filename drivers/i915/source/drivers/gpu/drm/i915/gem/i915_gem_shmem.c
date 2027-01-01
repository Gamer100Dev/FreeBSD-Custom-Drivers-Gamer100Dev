/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright © 2014-2016 Intel Corporation
 */

#include <linux/pagevec.h>
#include <linux/shmem_fs.h>
#include <linux/swap.h>

#ifdef __FreeBSD__
#include <vm/vm_page.h>
#include <vm/vm_pager.h>
#endif

#include <drm/drm_cache.h>

#include "gem/i915_gem_region.h"
#include "i915_drv.h"
#include "i915_gem_object.h"
#include "i915_gem_tiling.h"
#include "i915_gemfs.h"
#include "i915_scatterlist.h"
#include "i915_trace.h"
#ifdef __FreeBSD__
#include "gt/shmem_utils.h"
#include "i915_freebsd_vm.h"
#ifdef __FreeBSD__
MALLOC_DECLARE(M_I915VM);
#endif

/* A shared VM iterator handles nonresident suffixes. The caller owns
 * every successfully wired page, even on a short return. */
unsigned int i915_shmem_grab(vm_object_t mapping, vm_pindex_t start,
			     vm_page_t *pages, unsigned int count)
{
	return fb_grab(mapping, start, pages, count, &(bool){true});
}

static struct folio *fb_read_folio(vm_object_t mapping, vm_pindex_t index)
{
	vm_page_t page;

	if (!fb_grab(mapping, index, &page, 1, &(bool){true}))
		return ERR_PTR(-EINVAL);
	return page_folio(page);
}

static void fb_finish_write(vm_object_t mapping, struct folio *folio, bool changed)
{
	vm_page_t page = &folio->page;

	if (changed) {
		VM_OBJECT_WLOCK(mapping);
		vm_page_dirty(page);
		VM_OBJECT_WUNLOCK(mapping);
	}
	vm_page_unwire(page, PQ_ACTIVE);
}
#endif

#if !defined(__FreeBSD_version) || __FreeBSD_version < 1400080
static inline unsigned long totalram_pages(void) { return physmem; }
#endif

#ifndef __FreeBSD__
/*
 * Move folios to appropriate lru and release the batch, decrementing the
 * ref count of those folios.
 */
static void check_release_folio_batch(struct folio_batch *fbatch)
{
	check_move_unevictable_folios(fbatch);
	__folio_batch_release(fbatch);
	cond_resched();
}
#endif

#ifdef __FreeBSD__
void shmem_sg_free_table(struct sg_table *st, vm_object_t mapping,
			 bool dirty, bool backup)
#else
void shmem_sg_free_table(struct sg_table *st, struct address_space *mapping,
			 bool dirty, bool backup)
#endif
{
	struct sgt_iter sgt_iter;
#ifdef __FreeBSD__
	unsigned int released = 0;
#else
	struct folio_batch fbatch;
	struct folio *last = NULL;
#endif
	struct page *page;

#ifdef __linux__
	mapping_clear_unevictable(mapping);
	folio_batch_init(&fbatch);
#endif

	for_each_sgt_page(page, sgt_iter, st) {
		struct folio *folio = page_folio(page);

#ifndef __FreeBSD__
		if (folio == last)
			continue;
		last = folio;
#endif
		if (dirty)
			folio_mark_dirty(folio);

		if (backup)
			folio_mark_accessed(folio);

#ifdef __FreeBSD__
		/* Single-page folios, no LRU move. Match release_pages(). */
		vm_page_unwire(page, PQ_ACTIVE);
		if (++released == PAGEVEC_SIZE) {
			released = 0;
			cond_resched();
		}
#else
		if (!folio_batch_add(&fbatch, folio))
			check_release_folio_batch(&fbatch);
#endif
	}
#ifdef __FreeBSD__
	if (released)
		cond_resched();
#else
	if (fbatch.nr)
		check_release_folio_batch(&fbatch);
#endif

	sg_free_table(st);
}

#ifdef __FreeBSD__
static void shmem_release_page_array(struct page **pages, unsigned int count)
{
	while (count) {
		unsigned int nr = min_t(unsigned int, count, PAGEVEC_SIZE);

		/* All entries came from the swap-backed VM object. */
		for (unsigned int j = 0; j < nr; j++)
			vm_page_unwire(pages[j], PQ_ACTIVE);
		pages += nr;
		count -= nr;
		cond_resched();
	}
}
#endif

int shmem_sg_alloc_table(struct drm_i915_private *i915, struct sg_table *st,
			 size_t size, struct intel_memory_region *mr,
#ifdef __FreeBSD__
			 vm_object_t mapping,
#else
			 struct address_space *mapping,
#endif
			 unsigned int max_segment)
{
	unsigned int page_count; /* restricted by sg_alloc_table */
	unsigned long i;
	struct scatterlist *sg = NULL;
#ifdef __FreeBSD__
	struct page *inline_pages[8], **page_list;
#endif
	unsigned long next_pfn = 0;	/* suppress gcc warning */
	gfp_t noreclaim;
	int ret;

	if (overflows_type(size / PAGE_SIZE, page_count))
		return -E2BIG;

	page_count = size / PAGE_SIZE;
	/*
	 * If there's no chance of allocating enough pages for the whole
	 * object, bail early.
	 */
	if (size > resource_size(&mr->region))
		return -ENOMEM;

#ifdef __FreeBSD__
	/* Only the initialized prefix is released on failure. */
	/* A page-sized DMA limit leaves no runs to discover. */
	if (max_segment == PAGE_SIZE || page_count == 1)
		page_list = NULL;
	else if (page_count && page_count <= ARRAY_SIZE(inline_pages))
		page_list = inline_pages;
	else
		page_list = page_count ? mallocarray(page_count, sizeof(*page_list),
						 M_I915VM, M_NOWAIT) : NULL;
	if (page_list == NULL) {
#endif
		if (sg_alloc_table(st, page_count, GFP_KERNEL | __GFP_NOWARN))
			return -ENOMEM;
#ifdef __FreeBSD__
	}
#endif

	/*
	 * Get the list of pages out of our struct file.  They'll be pinned
	 * at this point until we release them.
	 *
	 * Fail silently without starting the shrinker
	 */
#ifdef __FreeBSD__
	noreclaim = 0;
#else
	mapping_set_unevictable(mapping);
	noreclaim = mapping_gfp_constraint(mapping, ~__GFP_RECLAIM);
#endif
	noreclaim |= __GFP_NORETRY | __GFP_NOWARN;

#ifdef __FreeBSD__
	if (page_list == NULL) {
#endif
		sg = st->sgl;
		st->nents = 0;
#ifdef __FreeBSD__
	}
#endif
	for (i = 0; i < page_count; i++) {
		struct folio *folio;
		unsigned long nr_pages;
		const unsigned int shrink[] = {
			I915_SHRINK_BOUND | I915_SHRINK_UNBOUND,
			0,
		}, *s = shrink;
		gfp_t gfp = noreclaim;

		do {
			cond_resched();
#ifdef __FreeBSD__
			(void)gfp;
			folio = fb_read_folio(mapping, i);
#else
			folio = shmem_read_folio_gfp(mapping, i, gfp);
#endif
			if (!IS_ERR(folio))
				break;

			if (!*s) {
				ret = PTR_ERR(folio);
				goto err_sg;
			}

			i915_gem_shrink(NULL, i915, 2 * page_count, NULL, *s++);

			/*
			 * We've tried hard to allocate the memory by reaping
			 * our own buffer, now let the real VM do its job and
			 * go down in flames if truly OOM.
			 *
			 * However, since graphics tend to be disposable,
			 * defer the oom here by reporting the ENOMEM back
			 * to userspace.
			 */
			if (!*s) {
				/* reclaim and warn, but no oom */
#ifdef __linux__
				gfp = mapping_gfp_mask(mapping);
#endif

				/*
				 * Our bo are always dirty and so we require
				 * kswapd to reclaim our pages (direct reclaim
				 * does not effectively begin pageout of our
				 * buffers on its own). However, direct reclaim
				 * only waits for kswapd when under allocation
				 * congestion. So as a result __GFP_RECLAIM is
				 * unreliable and fails to actually reclaim our
				 * dirty pages -- unless you try over and over
				 * again with !__GFP_NORETRY. However, we still
				 * want to fail this allocation rather than
				 * trigger the out-of-memory killer and for
				 * this we want __GFP_RETRY_MAYFAIL.
				 */
				gfp |= __GFP_RETRY_MAYFAIL | __GFP_NOWARN;
			}
		} while (1);

#ifdef __FreeBSD__
		if (page_list != NULL) {
			page_list[i] = &folio->page;
			/* One page per FreeBSD folio. Defer run detection. */
			GEM_BUG_ON(gfp & __GFP_DMA32 &&
				   folio_pfn(folio) + 1 >= 0x00100000UL);
			continue;
		}
#endif
		nr_pages = min_array(((unsigned long[]) {
					folio_nr_pages(folio),
					page_count - i,
					max_segment / PAGE_SIZE,
				      }), 3);

		{
			if (!i ||
			    sg->length >= max_segment ||
			    folio_pfn(folio) != next_pfn) {
				if (i)
					sg = sg_next(sg);

				st->nents++;
				sg_set_folio(sg, folio, nr_pages * PAGE_SIZE, 0);
			} else {
				nr_pages = min_t(unsigned long, nr_pages,
						 (max_segment - sg->length) / PAGE_SIZE);

				sg->length += nr_pages * PAGE_SIZE;
			}
		}
		next_pfn = folio_pfn(folio) + nr_pages;
		i += nr_pages - 1;

		/* Check that the i965g/gm workaround works. */
		GEM_BUG_ON(gfp & __GFP_DMA32 && next_pfn >= 0x00100000UL);
	}
#ifdef __FreeBSD__
	if (page_list != NULL) {
		ret = sg_alloc_table_from_pages_segment(st, page_list, page_count,
			0, size, max_segment, GFP_KERNEL | __GFP_NOWARN);
		if (ret)
			shmem_release_page_array(page_list, page_count);
		if (page_list != inline_pages)
			free(page_list, M_I915VM);
		return ret;
	}
#endif
	if (sg) /* loop terminated early; short sg table */
		sg_mark_end(sg);

	/* Trim unused sg entries to avoid wasting memory. */
	i915_sg_trim(st);

	return 0;
err_sg:
#ifdef __FreeBSD__
	if (page_list != NULL) {
		shmem_release_page_array(page_list, i);
		if (page_list != inline_pages)
			free(page_list, M_I915VM);
		return ret;
	}
#endif
	if (st->nents) {
		sg_mark_end(sg);
		shmem_sg_free_table(st, mapping, false, false);
	} else {
		mapping_clear_unevictable(mapping);
		sg_free_table(st);
	}

	/*
	 * shmemfs first checks if there is enough memory to allocate the page
	 * and reports ENOSPC should there be insufficient, along with the usual
	 * ENOMEM for a genuine allocation failure.
	 *
	 * We use ENOSPC in our driver to mean that we have run out of aperture
	 * space and so want to translate the error from shmemfs back to our
	 * usual understanding of ENOMEM.
	 */
	if (ret == -ENOSPC)
		ret = -ENOMEM;

	return ret;
}

static int shmem_get_pages(struct drm_i915_gem_object *obj)
{
	struct drm_i915_private *i915 = to_i915(obj->base.dev);
	struct intel_memory_region *mem = obj->mm.region;
#ifdef __FreeBSD__
	vm_object_t mapping = obj->base.backing;
#else
	struct address_space *mapping = obj->base.filp->f_mapping;
#endif
	unsigned int max_segment = i915_sg_segment_size(i915->drm.dev);
	struct sg_table *st;
	int ret;

	/*
	 * Assert that the object is not currently in any GPU domain. As it
	 * wasn't in the GTT, there shouldn't be any way it could have been in
	 * a GPU cache
	 */
	GEM_BUG_ON(obj->read_domains & I915_GEM_GPU_DOMAINS);
	GEM_BUG_ON(obj->write_domain & I915_GEM_GPU_DOMAINS);

rebuild_st:
#ifdef __FreeBSD__
	if (i915_native_vm && IS_ALDERLAKE_P(i915) &&
	    obj->base.size <= resource_size(&mem->region)) {
		st = fb_build_pages(mapping, obj->base.size, max_segment);
		if (st) {
			ret = i915_gem_gtt_prepare_pages(obj, st);
			if (!ret) {
				obj->mm.fb_pages = st;
				goto mapped;
			}
			fb_drop_pages(st, mapping, false, false);
			if (max_segment > PAGE_SIZE) {
				max_segment = PAGE_SIZE;
				goto rebuild_st;
			}
			dev_warn(i915->drm.dev, "Native GEM DMA mapping failed\n");
			return ret == -ENOSPC ? -ENOMEM : ret;
		}
	}
#endif
#ifdef __FreeBSD__
	st = malloc(sizeof(*st), M_I915VM, M_WAITOK);
#else
	st = kmalloc(sizeof(*st), GFP_KERNEL | __GFP_NOWARN);
#endif
	if (!st)
		return -ENOMEM;

	ret = shmem_sg_alloc_table(i915, st, obj->base.size, mem, mapping,
				   max_segment);
	if (ret)
		goto err_st;

	ret = i915_gem_gtt_prepare_pages(obj, st);
	if (ret) {
		/*
		 * DMA remapping failed? One possible cause is that
		 * it could not reserve enough large entries, asking
		 * for PAGE_SIZE chunks instead may be helpful.
		 */
		if (max_segment > PAGE_SIZE) {
			shmem_sg_free_table(st, mapping, false, false);
#ifdef __FreeBSD__
			free(st, M_I915VM);
#else
			kfree(st);
#endif

			max_segment = PAGE_SIZE;
			goto rebuild_st;
		} else {
			dev_warn(i915->drm.dev,
				 "Failed to DMA remap %zu pages\n",
				 obj->base.size >> PAGE_SHIFT);
			goto err_pages;
		}
	}

	/* The DMA map is live for either backing implementation. */
#ifdef __FreeBSD__
mapped:
#endif
	if (i915_gem_object_needs_bit17_swizzle(obj))
		i915_gem_object_do_bit_17_swizzle(obj, st);

	if (i915_gem_object_can_bypass_llc(obj))
		obj->cache_dirty = true;

	__i915_gem_object_set_pages(obj, st);

	return 0;

err_pages:
	shmem_sg_free_table(st, mapping, false, false);
	/*
	 * shmemfs first checks if there is enough memory to allocate the page
	 * and reports ENOSPC should there be insufficient, along with the usual
	 * ENOMEM for a genuine allocation failure.
	 *
	 * We use ENOSPC in our driver to mean that we have run out of aperture
	 * space and so want to translate the error from shmemfs back to our
	 * usual understanding of ENOMEM.
	 */
err_st:
	if (ret == -ENOSPC)
		ret = -ENOMEM;

#ifdef __FreeBSD__
	free(st, M_I915VM);
#else
	kfree(st);
#endif

	return ret;
}

static int
shmem_truncate(struct drm_i915_gem_object *obj)
{
	/*
	 * Our goal here is to return as much of the memory as
	 * is possible back to the system as we are called from OOM.
	 * To do this we must instruct the shmfs to drop all of its
	 * backing pages, *now*.
	 */
#ifdef __FreeBSD__
	vm_object_t mapping = obj->base.backing;

	VM_OBJECT_WLOCK(mapping);
	vm_object_page_remove(mapping, 0, 0, 0);
	VM_OBJECT_WUNLOCK(mapping);
#else
	shmem_truncate_range(file_inode(obj->base.filp), 0, (loff_t)-1);
#endif
	obj->mm.madv = __I915_MADV_PURGED;
	obj->mm.pages = ERR_PTR(-EFAULT);

	return 0;
}

#ifdef __FreeBSD__
void __shmem_writeback(size_t size, vm_object_t mapping)
{
}
#else
void __shmem_writeback(size_t size, struct address_space *mapping)
{
	struct writeback_control wbc = {
		.sync_mode = WB_SYNC_NONE,
		.nr_to_write = SWAP_CLUSTER_MAX,
		.range_start = 0,
		.range_end = LLONG_MAX,
		.for_reclaim = 1,
	};
	unsigned long i;

	/*
	 * Leave mmapings intact (GTT will have been revoked on unbinding,
	 * leaving only CPU mmapings around) and add those pages to the LRU
	 * instead of invoking writeback so they are aged and paged out
	 * as normal.
	 */

	/* Begin writeback on each dirty page */
	for (i = 0; i < size >> PAGE_SHIFT; i++) {
		struct page *page;

		page = find_lock_page(mapping, i);
		if (!page)
			continue;

		if (!page_mapped(page) && clear_page_dirty_for_io(page)) {
			int ret;

			SetPageReclaim(page);
			ret = mapping->a_ops->writepage(page, &wbc);
			if (!PageWriteback(page))
				ClearPageReclaim(page);
			if (!ret)
				goto put;
		}
		unlock_page(page);
put:
		put_page(page);
	}
}
#endif

static void
shmem_writeback(struct drm_i915_gem_object *obj)
{
#ifdef __FreeBSD__
	__shmem_writeback(obj->base.size, obj->base.backing);
#else
	__shmem_writeback(obj->base.size, obj->base.filp->f_mapping);
#endif
}

static int shmem_shrink(struct drm_i915_gem_object *obj, unsigned int flags)
{
	switch (obj->mm.madv) {
	case I915_MADV_DONTNEED:
		return i915_gem_object_truncate(obj);
	case __I915_MADV_PURGED:
		return 0;
	}

	if (flags & I915_GEM_OBJECT_SHRINK_WRITEBACK)
		shmem_writeback(obj);

	return 0;
}

void
__i915_gem_object_release_shmem(struct drm_i915_gem_object *obj,
				struct sg_table *pages,
				bool needs_clflush)
{
	struct drm_i915_private *i915 = to_i915(obj->base.dev);

	GEM_BUG_ON(obj->mm.madv == __I915_MADV_PURGED);

	if (obj->mm.madv == I915_MADV_DONTNEED)
		obj->mm.dirty = false;

	if (needs_clflush &&
	    (obj->read_domains & I915_GEM_DOMAIN_CPU) == 0 &&
	    !(obj->cache_coherent & I915_BO_CACHE_COHERENT_FOR_READ))
		drm_clflush_sg(pages);

	__start_cpu_write(obj);
	/*
	 * On non-LLC igfx platforms, force the flush-on-acquire if this is ever
	 * swapped-in. Our async flush path is not trust worthy enough yet(and
	 * happens in the wrong order), and with some tricks it's conceivable
	 * for userspace to change the cache-level to I915_CACHE_NONE after the
	 * pages are swapped-in, and since execbuf binds the object before doing
	 * the async flush, we have a race window.
	 */
	if (!HAS_LLC(i915) && !IS_DGFX(i915))
		obj->cache_dirty = true;
}

void i915_gem_object_put_pages_shmem(struct drm_i915_gem_object *obj, struct sg_table *pages)
{
	__i915_gem_object_release_shmem(obj, pages, true);

	i915_gem_gtt_finish_pages(obj, pages);

	if (i915_gem_object_needs_bit17_swizzle(obj))
		i915_gem_object_save_bit_17_swizzle(obj, pages);

#ifdef __FreeBSD__
	if (obj->mm.fb_pages == pages) {
		obj->mm.fb_pages = NULL;
		fb_drop_pages(pages, obj->base.backing, obj->mm.dirty,
			      obj->mm.madv == I915_MADV_WILLNEED);
		obj->mm.dirty = false;
		return;
	}
	shmem_sg_free_table(pages, obj->base.backing,
			    obj->mm.dirty, obj->mm.madv == I915_MADV_WILLNEED);
#else
	shmem_sg_free_table(pages, file_inode(obj->base.filp)->i_mapping,
			    obj->mm.dirty, obj->mm.madv == I915_MADV_WILLNEED);
#endif
#ifdef __FreeBSD__
	free(pages, M_I915VM);
#else
	kfree(pages);
#endif
	obj->mm.dirty = false;
}

static void
shmem_put_pages(struct drm_i915_gem_object *obj, struct sg_table *pages)
{
	if (likely(i915_gem_object_has_struct_page(obj)))
		i915_gem_object_put_pages_shmem(obj, pages);
	else
		i915_gem_object_put_pages_phys(obj, pages);
}

static int
shmem_pwrite(struct drm_i915_gem_object *obj,
	     const struct drm_i915_gem_pwrite *arg)
{
#ifdef __FreeBSD__
	vm_object_t mapping = obj->base.backing;
#else
	struct address_space *mapping = obj->base.filp->f_mapping;
	const struct address_space_operations *aops = mapping->a_ops;
#endif
	char __user *user_data = u64_to_user_ptr(arg->data_ptr);
	u64 remain;
	loff_t pos;
	unsigned int pg;

	/* Caller already validated user args */
	GEM_BUG_ON(!access_ok(user_data, arg->size));

	if (!i915_gem_object_has_struct_page(obj))
		return i915_gem_object_pwrite_phys(obj, arg);

	/*
	 * Before we instantiate/pin the backing store for our use, we
	 * can prepopulate the shmemfs filp efficiently using a write into
	 * the pagecache. We avoid the penalty of instantiating all the
	 * pages, important if the user is just writing to a few and never
	 * uses the object on the GPU, and using a direct write into shmemfs
	 * allows it to avoid the cost of retrieving a page (either swapin
	 * or clearing-before-use) before it is overwritten.
	 */
	if (i915_gem_object_has_pages(obj))
		return -ENODEV;

	if (obj->mm.madv != I915_MADV_WILLNEED)
		return -EFAULT;

	/*
	 * Before the pages are instantiated the object is treated as being
	 * in the CPU domain. The pages will be clflushed as required before
	 * use, and we can freely write into the pages directly. If userspace
	 * races pwrite with any other operation; corruption will ensue -
	 * that is userspace's prerogative!
	 */

	remain = arg->size;
	pos = arg->offset;
	pg = offset_in_page(pos);

	do {
		unsigned int len, unwritten;
		struct folio *folio;
		void *data, *vaddr;
		int err;
#ifdef __linux__
		char __maybe_unused c;
#endif

		len = PAGE_SIZE - pg;
		if (len > remain)
			len = remain;

#ifdef __FreeBSD__
		(void)data;
		(void)err;
		folio = fb_read_folio(mapping, OFF_TO_IDX(pos));
		if (IS_ERR(folio))
			return PTR_ERR(folio);
#else
		/* Prefault the user page to reduce potential recursion */
		err = __get_user(c, user_data);
		if (err)
			return err;

		err = __get_user(c, user_data + len - 1);
		if (err)
			return err;

		err = aops->write_begin(obj->base.filp, mapping, pos, len,
					&folio, &data);
		if (err < 0)
			return err;
#endif

		vaddr = kmap_local_folio(folio, offset_in_folio(folio, pos));
		pagefault_disable();
		unwritten = __copy_from_user_inatomic(vaddr, user_data, len);
		pagefault_enable();
		kunmap_local(vaddr);

#ifdef __linux__
		err = aops->write_end(obj->base.filp, mapping, pos, len,
				      len - unwritten, folio, data);
		if (err < 0)
			return err;
#else
		fb_finish_write(mapping, folio, unwritten < len);
#endif

		/* We don't handle -EFAULT, leave it to the caller to check */
		if (unwritten)
			return -ENODEV;

		remain -= len;
		user_data += len;
		pos += len;
		pg = 0;
	} while (remain);

	return 0;
}

static int
shmem_pread(struct drm_i915_gem_object *obj,
	    const struct drm_i915_gem_pread *arg)
{
	if (!i915_gem_object_has_struct_page(obj))
		return i915_gem_object_pread_phys(obj, arg);

	return -ENODEV;
}

static void shmem_release(struct drm_i915_gem_object *obj)
{
	if (i915_gem_object_has_struct_page(obj))
		i915_gem_object_release_memory_region(obj);

#ifdef __FreeBSD__
	vm_object_deallocate(obj->base.backing);
#else
	fput(obj->base.filp);
#endif
}

const struct drm_i915_gem_object_ops i915_gem_shmem_ops = {
	.name = "i915_gem_object_shmem",
	.flags = I915_GEM_OBJECT_IS_SHRINKABLE,

	.get_pages = shmem_get_pages,
	.put_pages = shmem_put_pages,
	.truncate = shmem_truncate,
	.shrink = shmem_shrink,

	.pwrite = shmem_pwrite,
	.pread = shmem_pread,

	.release = shmem_release,
};

static int __create_shmem(struct drm_i915_private *i915,
			  struct drm_gem_object *obj,
			  resource_size_t size)
{
#ifdef __FreeBSD__
	return drm_gem_object_init(&i915->drm, obj, size);
#else
	unsigned long flags = VM_NORESERVE;
	struct file *filp;

	drm_gem_private_object_init(&i915->drm, obj, size);

	/* XXX: The __shmem_file_setup() function returns -EINVAL if size is
	 * greater than MAX_LFS_FILESIZE.
	 * To handle the same error as other code that returns -E2BIG when
	 * the size is too large, we add a code that returns -E2BIG when the
	 * size is larger than the size that can be handled.
	 * If BITS_PER_LONG is 32, size > MAX_LFS_FILESIZE is always false,
	 * so we only needs to check when BITS_PER_LONG is 64.
	 * If BITS_PER_LONG is 32, E2BIG checks are processed when
	 * i915_gem_object_size_2big() is called before init_object() callback
	 * is called.
	 */
#ifdef __linux__
	// BSD: There are no hardcoded size limit in swap_pager_alloc.
	if (BITS_PER_LONG == 64 && size > MAX_LFS_FILESIZE)
		return -E2BIG;
#endif

	if (i915->mm.gemfs)
#ifdef __linux__
		filp = shmem_file_setup_with_mnt(i915->mm.gemfs, "i915", size,
						 flags);
#elif defined(__FreeBSD__)
		panic("i915_gem.c: gemfs not supported\n");
#endif
	else
		filp = shmem_file_setup("i915", size, flags);
	if (IS_ERR(filp))
		return PTR_ERR(filp);

	obj->filp = filp;
	return 0;
#endif
}

static int shmem_object_init(struct intel_memory_region *mem,
			     struct drm_i915_gem_object *obj,
			     resource_size_t offset,
			     resource_size_t size,
			     resource_size_t page_size,
			     unsigned int flags)
{
	static struct lock_class_key lock_class;
	struct drm_i915_private *i915 = mem->i915;
#ifdef __linux__
	struct address_space *mapping;
#endif
	unsigned int cache_level;
	gfp_t mask;
	int ret;

	ret = __create_shmem(i915, &obj->base, size);
	if (ret)
		return ret;

	mask = GFP_HIGHUSER | __GFP_RECLAIMABLE;
	if (IS_I965GM(i915) || IS_I965G(i915)) {
		/* 965gm cannot relocate objects above 4GiB. */
		mask &= ~__GFP_HIGHMEM;
		mask |= __GFP_DMA32;
	}

#ifdef __linux__
	mapping = obj->base.filp->f_mapping;
	mapping_set_gfp_mask(mapping, mask);
	GEM_BUG_ON(!(mapping_gfp_mask(mapping) & __GFP_RECLAIM));
#endif

	i915_gem_object_init(obj, &i915_gem_shmem_ops, &lock_class, flags);
	obj->mem_flags |= I915_BO_FLAG_STRUCT_PAGE;
	obj->write_domain = I915_GEM_DOMAIN_CPU;
	obj->read_domains = I915_GEM_DOMAIN_CPU;

	/*
	 * MTL doesn't snoop CPU cache by default for GPU access (namely
	 * 1-way coherency). However some UMD's are currently depending on
	 * that. Make 1-way coherent the default setting for MTL. A follow
	 * up patch will extend the GEM_CREATE uAPI to allow UMD's specify
	 * caching mode at BO creation time
	 */
	if (HAS_LLC(i915) || (GRAPHICS_VER_FULL(i915) >= IP_VER(12, 70)))
		/* On some devices, we can have the GPU use the LLC (the CPU
		 * cache) for about a 10% performance improvement
		 * compared to uncached.  Graphics requests other than
		 * display scanout are coherent with the CPU in
		 * accessing this cache.  This means in this mode we
		 * don't need to clflush on the CPU side, and on the
		 * GPU side we only need to flush internal caches to
		 * get data visible to the CPU.
		 *
		 * However, we maintain the display planes as UC, and so
		 * need to rebind when first used as such.
		 */
		cache_level = I915_CACHE_LLC;
	else
		cache_level = I915_CACHE_NONE;

	i915_gem_object_set_cache_coherency(obj, cache_level);

	i915_gem_object_init_memory_region(obj, mem);

	return 0;
}

struct drm_i915_gem_object *
i915_gem_object_create_shmem(struct drm_i915_private *i915,
			     resource_size_t size)
{
	return i915_gem_object_create_region(i915->mm.regions[INTEL_REGION_SMEM],
					     size, 0, 0);
}

/* Allocate a new GEM object and fill it with the supplied data */
struct drm_i915_gem_object *
i915_gem_object_create_shmem_from_data(struct drm_i915_private *i915,
				       const void *data, resource_size_t size)
{
	struct drm_i915_gem_object *obj;
#ifdef __FreeBSD__
	vm_object_t file;
#else
	struct file *file;
#endif
#ifdef __linux__
	const struct address_space_operations *aops;
#endif
	loff_t pos;
	int err;

	GEM_WARN_ON(IS_DGFX(i915));
	obj = i915_gem_object_create_shmem(i915, round_up(size, PAGE_SIZE));
	if (IS_ERR(obj))
		return obj;

	GEM_BUG_ON(obj->write_domain != I915_GEM_DOMAIN_CPU);

#ifdef __FreeBSD__
	file = obj->base.backing;
#else
	file = obj->base.filp;
#endif
#if defined(__FreeBSD__) && defined(__amd64__)
	if (i915_native_vm && IS_ALDERLAKE_P(i915)) {
		err = fb_init_data(file, data, size);
		if (err)
			goto fail;
		return obj;
	}
#endif
#ifdef __linux__
	aops = file->f_mapping->a_ops;
#endif
	pos = 0;
	do {
		unsigned int len = min_t(typeof(size), size, PAGE_SIZE);
		struct folio *folio;
		void *fsdata;

#ifdef __linux__
		err = aops->write_begin(file, file->f_mapping, pos, len,
					&folio, &fsdata);
		if (err < 0)
			goto fail;
#elif defined(__FreeBSD__)
		(void)fsdata;
		folio = fb_read_folio(file, OFF_TO_IDX(pos));
		if (IS_ERR(folio)) {
			err = PTR_ERR(folio);
			goto fail;
		}
#endif

		memcpy_to_folio(folio, offset_in_folio(folio, pos), data, len);

#ifdef __linux__
		err = aops->write_end(file, file->f_mapping, pos, len, len,
				      folio, fsdata);
		if (err < 0)
			goto fail;
#elif defined(__FreeBSD__)
		fb_finish_write(file, folio, len != 0);
#endif

		size -= len;
		data += len;
		pos += len;
	} while (size);

	return obj;

fail:
	i915_gem_object_put(obj);
	return ERR_PTR(err);
}

static int init_shmem(struct intel_memory_region *mem)
{
	i915_gemfs_init(mem->i915);
	intel_memory_region_set_name(mem, "system");

	return 0; /* We have fallback to the kernel mnt if gemfs init failed. */
}

static int release_shmem(struct intel_memory_region *mem)
{
	i915_gemfs_fini(mem->i915);
	return 0;
}

static const struct intel_memory_region_ops shmem_region_ops = {
	.init = init_shmem,
	.release = release_shmem,
	.init_object = shmem_object_init,
};

struct intel_memory_region *i915_gem_shmem_setup(struct drm_i915_private *i915,
						 u16 type, u16 instance)
{
	return intel_memory_region_create(i915, 0,
					  totalram_pages() << PAGE_SHIFT,
					  PAGE_SIZE, 0, 0,
					  type, instance,
					  &shmem_region_ops);
}

bool i915_gem_object_is_shmem(const struct drm_i915_gem_object *obj)
{
	return obj->ops == &i915_gem_shmem_ops;
}
