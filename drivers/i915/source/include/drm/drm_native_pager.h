/* SPDX-License-Identifier: GPL-2.0 OR MIT */
/**************************************************************************
 *
 * Copyright (c) 2006-2009 VMware, Inc., Palo Alto, CA., USA
 * All Rights Reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sub license, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice (including the
 * next paragraph) shall be included in all copies or substantial portions
 * of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NON-INFRINGEMENT. IN NO EVENT SHALL
 * THE COPYRIGHT HOLDERS, AUTHORS AND/OR ITS SUPPLIERS BE LIABLE FOR ANY CLAIM,
 * DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
 * OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE
 * USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 **************************************************************************/
/*
 * Authors: Thomas Hellstrom <thellstrom-at-vmware-dot-com>
 */

/* Shared from the FreeBSD TTM managed-pager implementation. */
#ifndef DRM_NATIVE_PAGER_H
#define DRM_NATIVE_PAGER_H
#include <vm/vm_pager.h>
#include <vm/vm_radix.h>

/*
 * A GEM pin, TT wire or the device resource reservation holds the source page.
 * Keep successful insertions xbusy for managed-pager populate. If a
 * source cannot move, stop at the current prefix. The pager retries
 * the initial fault when we have not published any pages.
 */
static inline vm_fault_t
drm_pager_publish(struct vm_area_struct *vma, unsigned long address,
    vm_page_t page, pgprot_t prot)
{
	vm_object_t obj = vma->vm_obj, source;
	vm_pindex_t idx = OFF_TO_IDX(address - vma->vm_start);
	vm_page_t resident;

	VM_OBJECT_ASSERT_WLOCKED(obj);
	resident = vm_page_grab(obj, idx, VM_ALLOC_NOCREAT);
	if (resident != NULL) {
		page = resident;
		goto publish;
	}
	if (page == NULL)
		return VM_FAULT_SIGBUS;
	if (!vm_page_tryxbusy(page)) {
		/* Do not wait on a page already busied by this prefault. */
		if (vma->vm_pfn_count || !vm_page_wired(page))
			return VM_FAULT_NOPAGE;
		VM_OBJECT_WUNLOCK(obj);
		if (vm_page_busy_acquire(page, VM_ALLOC_WAITFAIL))
			vm_page_xunbusy(page);
		VM_OBJECT_WLOCK(obj);
		return VM_FAULT_NOPAGE;
	}
	source = page->object;
	if (source != NULL) {
		struct pctrie_iter old_pages;

		/* An exclusive busy holds identity. Never block acquiring a
		 * second object lock. Do not steal a mapped or invalid page.
		 */
		if (source == obj || !VM_OBJECT_TRYWLOCK(source))
			goto retry;
		if (pmap_page_is_mapped(page) || !vm_page_all_valid(page) ||
		    (source->flags & OBJ_DEAD)) {
			VM_OBJECT_WUNLOCK(source);
			goto retry;
		}
		vm_page_iter_init(&old_pages, source);
		if (vm_radix_iter_lookup(&old_pages, page->pindex) != page) {
			VM_OBJECT_WUNLOCK(source);
			goto retry;
		}
		/* Rename inserts before removing the old entry, retaining
		 * the source object reference on allocation failure.
		 */
		vm_pager_page_unswapped(page);
		bool moved = vm_page_iter_rename(&old_pages, page, obj, idx);
		VM_OBJECT_WUNLOCK(source);
		if (!moved) {
			vm_page_xunbusy(page);
			return VM_FAULT_OOM;
		}
	} else if (vm_page_insert(page, obj, idx) != 0) {
		vm_page_xunbusy(page);
		return VM_FAULT_OOM;
	}
	vm_page_valid(page);
publish:
	pmap_page_set_memattr(page, pgprot2cachemode(prot));
	if (vma->vm_pfn_count++ == 0)
		vma->vm_pfn_first = idx;
	return VM_FAULT_NOPAGE;
retry:
	vm_page_xunbusy(page);
	return VM_FAULT_NOPAGE;
}

/* FreeBSD keys the managed pager by the mmap offset handle. Revoking
 * the complete handle invalidates all aliases, including partial views. */
static inline void
drm_pager_revoke(void *handle)
{
	vm_object_t obj = cdev_pager_lookup(handle);
	if (obj != NULL) {
		cdev_mgtdev_pager_free_pages(obj);
		vm_object_deallocate(obj);
	}
}
#endif
