/**************************************************************************
 *
 * Copyright 2008-2009 VMware, Inc., Palo Alto, CA., USA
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

#ifndef _TTM_MODULE_H_
#define _TTM_MODULE_H_

#ifdef DRM_NATIVE_FREEBSD
#include <sys/malloc.h>
#include <sys/taskqueue.h>
#include <vm/vm.h>
#include <vm/vm_page.h>
MALLOC_DECLARE(M_TTM);
#if defined(__amd64__) && !defined(PAGE_IS_LKPI_PAGE)
#include <machine/bus.h>
/* Private tail of the non-external DMA directory, before the order array. */
struct ttm_map_owner {
	bus_dma_tag_t tag;
	bus_dmamap_t map;
};
#define TTM_NATIVE_DMA
#endif
vm_page_t ttm_pages_get(unsigned int, unsigned int, int);
void ttm_pages_drop(vm_page_t, unsigned int);
#endif

#define TTM_PFX "[TTM] "

struct dentry;
struct ttm_device;

extern struct dentry *ttm_debugfs_root;

void ttm_sys_man_init(struct ttm_device *bdev);

#endif /* _TTM_MODULE_H_ */
