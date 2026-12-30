// SPDX-License-Identifier: MIT
/*
 * Copyright © 2020 Intel Corporation
 */

#include <linux/iosys-map.h>
#include <linux/mm.h>
#include <linux/pagemap.h>
#include <linux/shmem_fs.h>
#include <linux/vmalloc.h>

#include "i915_drv.h"
#include "gem/i915_gem_object.h"
#include "gem/i915_gem_lmem.h"
#include "shmem_utils.h"

i915_image_t shmem_create_from_data(const char *name, void *data, size_t len)
{
	i915_image_t file;
	int err;

#ifdef __FreeBSD__
	if (!len || len > SIZE_MAX - (PAGE_SIZE - 1))
		return ERR_PTR(-EINVAL);
	file = drm_gem_swap_alloc(PAGE_ALIGN(len));
	if (!file)
		return ERR_PTR(-ENOMEM);
#else
	file = shmem_file_setup(name, PAGE_ALIGN(len), VM_NORESERVE);
	if (IS_ERR(file))
		return file;

#endif
	err = shmem_write(file, 0, data, len);
	if (err) {
#ifdef __FreeBSD__
		vm_object_deallocate(file);
#else
		fput(file);
#endif
		return ERR_PTR(err);
	}

	return file;
}

i915_image_t shmem_create_from_object(struct drm_i915_gem_object *obj)
{
	enum i915_map_type map_type;
	i915_image_t file;
	void *ptr;

	if (i915_gem_object_is_shmem(obj)) {
#ifdef __FreeBSD__
		file = obj->base.backing;
		if (!file)
			return ERR_PTR(-ENXIO);
		vm_object_reference(file);
#else
		file = obj->base.filp;
		atomic_long_inc(&file->f_count);
#endif
		return file;
	}

	map_type = i915_gem_object_is_lmem(obj) ? I915_MAP_WC : I915_MAP_WB;
	ptr = i915_gem_object_pin_map_unlocked(obj, map_type);
	if (IS_ERR(ptr))
		return ERR_CAST(ptr);

	file = shmem_create_from_data("", ptr, obj->base.size);
	i915_gem_object_unpin_map(obj);

	return file;
}

#ifdef __linux__
void *shmem_pin_map(i915_image_t file)
{
	struct page **pages;
	size_t n_pages, i;
	void *vaddr;

	n_pages = file->f_mapping->host->i_size >> PAGE_SHIFT;
	pages = kvmalloc_array(n_pages, sizeof(*pages), GFP_KERNEL);
	if (!pages)
		return NULL;

	for (i = 0; i < n_pages; i++) {
		pages[i] = shmem_read_mapping_page_gfp(file->f_mapping, i,
						       GFP_KERNEL);
		if (IS_ERR(pages[i]))
			goto err_page;
	}

	vaddr = vmap(pages, n_pages, VM_MAP_PUT_PAGES, PAGE_KERNEL);
	if (!vaddr)
		goto err_page;
	mapping_set_unevictable(file->f_mapping);
	return vaddr;
err_page:
	while (i--)
		put_page(pages[i]);
	kvfree(pages);
	return NULL;
}

void shmem_unpin_map(i915_image_t file, void *ptr)
{
	mapping_clear_unevictable(file->f_mapping);
	vfree(ptr);
}
#endif

#if defined(__FreeBSD__) && defined(__amd64__)
/* A bounded group of wires replaces one pager lookup and transient
 * mapping per page. Never hold a VM lock while copying to an IO map. */
static int fb_shmem_copy(vm_object_t mapping, loff_t off, void *ptr,
			 struct iosys_map *map, size_t map_off, size_t len,
			 bool write)
{
	vm_page_t pages[16];

	while (len) {
		unsigned int skip = offset_in_page(off);
		size_t bytes = MIN(len, sizeof(pages) / sizeof(*pages) * PAGE_SIZE - skip);
		unsigned int need = atop(round_page(skip + bytes));
		unsigned int got = i915_shmem_grab(mapping, OFF_TO_IDX(off), pages, need);

		for (unsigned int i = 0; i < got; i++) {
			size_t n = MIN(len, PAGE_SIZE - skip);
			vm_page_t page = pages[i];
			void *addr = (void *)PHYS_TO_DMAP(VM_PAGE_TO_PHYS(page));

			if (map)
				iosys_map_memcpy_to(map, map_off, addr + skip, n);
			else if (write)
				memcpy(addr + skip, ptr, n);
			else
				memcpy(ptr, addr + skip, n);
			if (map)
				map_off += n;
			else
				ptr += n;
			len -= n;
			skip = 0;
		}
		if (write && got)
			VM_OBJECT_WLOCK(mapping);
		for (unsigned int i = 0; i < got; i++) {
			if (write)
				vm_page_dirty(pages[i]);
			vm_page_reference(pages[i]);
			vm_page_unwire(pages[i], PQ_ACTIVE);
		}
		if (write && got)
			VM_OBJECT_WUNLOCK(mapping);
		if (got != need)
			return -EINVAL;
		off += bytes;
		if (len && !cold)
			maybe_yield();
	}
	return 0;
}
#endif

static int __shmem_rw(i915_image_t file, loff_t off,
		      void *ptr, size_t len,
		      bool write)
{
#if defined(__FreeBSD__) && defined(__amd64__)
	return fb_shmem_copy(file, off, ptr, NULL, 0, len, write);
#else
	unsigned long pfn;

	for (pfn = off >> PAGE_SHIFT; len; pfn++) {
		unsigned int this =
			min_t(size_t, PAGE_SIZE - offset_in_page(off), len);
		struct page *page;
		void *vaddr;

#ifdef __linux__
		page = shmem_read_mapping_page_gfp(file->f_mapping, pfn,
#elif defined(__FreeBSD__)
		page = shmem_read_mapping_page_gfp(file, pfn,
#endif
						   GFP_KERNEL);
		if (IS_ERR(page))
			return PTR_ERR(page);

		vaddr = kmap(page);
		if (write) {
			memcpy(vaddr + offset_in_page(off), ptr, this);
			set_page_dirty(page);
		} else {
			memcpy(ptr, vaddr + offset_in_page(off), this);
		}
		mark_page_accessed(page);
		kunmap(page);
		put_page(page);

		len -= this;
		ptr += this;
		off = 0;
	}

	return 0;
#endif
}

int shmem_read_to_iosys_map(i915_image_t file, loff_t off,
			    struct iosys_map *map, size_t map_off, size_t len)
{
#if defined(__FreeBSD__) && defined(__amd64__)
	return fb_shmem_copy(file, off, NULL, map, map_off, len, false);
#else
	unsigned long pfn;

	for (pfn = off >> PAGE_SHIFT; len; pfn++) {
		unsigned int this =
			min_t(size_t, PAGE_SIZE - offset_in_page(off), len);
		struct page *page;
		void *vaddr;

#ifdef __linux__
		page = shmem_read_mapping_page_gfp(file->f_mapping, pfn,
#elif defined(__FreeBSD__)
		page = shmem_read_mapping_page_gfp(file, pfn,
#endif
						   GFP_KERNEL);
		if (IS_ERR(page))
			return PTR_ERR(page);

		vaddr = kmap(page);
		iosys_map_memcpy_to(map, map_off, vaddr + offset_in_page(off),
				    this);
		mark_page_accessed(page);
		kunmap(page);
		put_page(page);

		len -= this;
		map_off += this;
		off = 0;
	}

	return 0;
#endif
}

int shmem_read(i915_image_t file, loff_t off, void *dst, size_t len)
{
	return __shmem_rw(file, off, dst, len, false);
}

int shmem_write(i915_image_t file, loff_t off, void *src, size_t len)
{
	return __shmem_rw(file, off, src, len, true);
}

#if IS_ENABLED(CONFIG_DRM_I915_SELFTEST)
#include "st_shmem_utils.c"
#endif
