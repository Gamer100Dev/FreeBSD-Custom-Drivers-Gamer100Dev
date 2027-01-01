/* SPDX-License-Identifier: MIT
 * Included by i915_gem_shmem.c. Only for ordinary swap-backed ADL-P GEM.
 * The object owns the wires. Export the existing SG layout to DMA and GTT.
 */
#include <sys/pctrie.h>

MALLOC_DEFINE(M_I915VM, "i915vm", "i915 native GEM backing");
extern int i915_native_vm;

#define FB_VM_GRAB 32
#include "i915_freebsd_index.h"

struct fb_writer {
	struct fb_pages *owner;
	struct scatterlist *block, *last;
	unsigned int used, capacity, limit, remaining;
	vm_paddr_t next_pa;
};

static bool fb_append(struct fb_writer *w, vm_page_t m)
{
	struct scatterlist *next;
	vm_paddr_t pa = VM_PAGE_TO_PHYS(m);

	if (w->last && w->next_pa == pa &&
	    w->last->length <= w->limit - PAGE_SIZE) {
		w->last->length += PAGE_SIZE;
	} else {
		if (w->used == w->capacity) {
			/* Short final blocks cannot need another chain link. */
			unsigned int slots = MIN(w->remaining, FB_VM_MORE);

			next = mallocarray(slots + 1, sizeof(*next),
					   M_I915VM, M_NOWAIT | M_ZERO);
			if (!next)
				return false;
			sg_chain(w->block, w->capacity + 1, next);
			w->block = next;
			w->capacity = slots;
			w->used = 0;
		}
		w->last = &w->block[w->used++];
		sg_set_page(w->last, m, PAGE_SIZE, 0);
		w->owner->table.orig_nents++;
	}
	w->next_pa = pa + PAGE_SIZE;
	w->remaining--;
	return true;
}

/* Called before DMA mapping or after the paired unmap. Never use sg_free_table
 * on inline/native blocks. Never hold the object lock across a yield.
 */
static void fb_drop_pages(struct sg_table *st, vm_object_t mapping,
			  bool dirty, bool accessed)
{
	struct fb_pages *owner = container_of(st, struct fb_pages, table);
	struct scatterlist *block = owner->head, *next;
	unsigned int left = st->orig_nents, capacity = FB_VM_HEAD;
	unsigned int n, i, j, batch = 0;
	vm_page_t page;

	while (left) {
		n = MIN(left, capacity);
		for (i = 0; i < n; i++) {
			vm_paddr_t base = VM_PAGE_TO_PHYS(sg_page(&block[i]));

			for (j = 0; j < block[i].length; j += PAGE_SIZE) {
				page = PHYS_TO_VM_PAGE(base + j);
				if (dirty) {
					if (!batch)
						VM_OBJECT_WLOCK(mapping);
					vm_page_dirty(page);
				}
				if (accessed)
					vm_page_reference(page);
				vm_page_unwire(page, PQ_ACTIVE);
				if (++batch == FB_VM_GRAB) {
					if (dirty)
						VM_OBJECT_WUNLOCK(mapping);
					batch = 0;
					if (!cold)
						maybe_yield();
				}
			}
		}
		if (dirty && batch)
			VM_OBJECT_WUNLOCK(mapping);
		batch = 0;
		left -= n;
		next = left ? sg_chain_ptr(&block[capacity]) : NULL;
		if (block != owner->head)
			free(block, M_I915VM);
		block = next;
		capacity = FB_VM_MORE;
	}
	for (i = 0; i < 2; i++)
		if (owner->index[i])
			free((void *)owner->index[i], M_I915VM);
	free(owner, M_I915VM);
}

/* Optimistic resident lookup. On a miss, share one VM iterator across
 * the bounded suffix. The pager handles lock drops and iterator resets.
 */
static unsigned int fb_grab(vm_object_t mapping, vm_pindex_t start,
			    vm_page_t *pages, unsigned int count, bool *resident)
{
	const int flags = VM_ALLOC_NORMAL | VM_ALLOC_NOBUSY | VM_ALLOC_WIRED;
	struct pctrie_iter iter;
	unsigned int i;

	for (i = 0; *resident && i < count; i++)
		if (vm_page_grab_valid_unlocked(&pages[i], mapping, start + i,
		    flags | VM_ALLOC_NOCREAT) != VM_PAGER_OK)
			break;
	if (i == count)
		return i;
	/* On first population most batches miss. Keep the pager's locked
	 * valid-page lookup for subsequent batches, including resident pages. */
	*resident = false;
	VM_OBJECT_WLOCK(mapping);
	vm_page_iter_init(&iter, mapping);
	for (; i < count; i++)
		if (vm_page_grab_valid_iter(&pages[i], mapping, start + i,
		    flags, &iter) != VM_PAGER_OK)
			break;
	VM_OBJECT_WUNLOCK(mapping);
	return i;
}

/* A partial failure rolls back every wire before the existing shrink/retry
 * path takes over. Scratch space is independent of the object size.
 */
static struct sg_table *fb_build_pages(vm_object_t mapping, size_t bytes,
				       unsigned int limit)
{
	struct fb_pages *p;
	struct fb_writer w = {};
	vm_page_t pages[FB_VM_GRAB];
	vm_pindex_t at = 0, count = bytes >> PAGE_SHIFT;
	unsigned int i, got, need;
	bool resident = true;

	if (!count || count > UINT_MAX || bytes % PAGE_SIZE ||
	    limit < PAGE_SIZE || limit % PAGE_SIZE || mapping->type != OBJT_SWAP)
		return NULL;
	p = malloc(sizeof(*p), M_I915VM, M_NOWAIT | M_ZERO);
	if (!p)
		return NULL;
	p->table.sgl = p->head;
	w.owner = p;
	w.block = p->head;
	w.capacity = FB_VM_HEAD;
	w.limit = limit;
	w.remaining = count;
	while (at < count) {
		need = MIN(count - at, FB_VM_GRAB);
		got = fb_grab(mapping, at, pages, need, &resident);
		for (i = 0; i < got; i++)
			if (!fb_append(&w, pages[i]))
				break;
		if (i != got || got != need) {
			while (i < got)
				vm_page_unwire(pages[i++], PQ_ACTIVE);
			fb_drop_pages(&p->table, mapping, false, false);
			return NULL;
		}
		at += got;
		if (!cold)
			maybe_yield();
	}
	sg_mark_end(w.last);
	p->table.nents = p->table.orig_nents;
	return &p->table;
}

#ifdef __amd64__
/* The object is private to the creator. Dirty CPU-initialized data before
 * the last wire drops, including a partial final page.
 */
static int fb_init_data(vm_object_t mapping, const u8 *src, size_t bytes)
{
	vm_page_t pages[FB_VM_GRAB];
	vm_pindex_t at = 0;
	unsigned int i, got, need;
	bool resident = true;

	while (bytes) {
		need = MIN(atop(round_page(bytes)), FB_VM_GRAB);
		got = fb_grab(mapping, at, pages, need, &resident);
		for (i = 0; i < got; i++) {
			size_t n = MIN(bytes, PAGE_SIZE);
			void *dst = (void *)PHYS_TO_DMAP(VM_PAGE_TO_PHYS(pages[i]));

			memcpy(dst, src, n);
			src += n;
			bytes -= n;
		}
		VM_OBJECT_WLOCK(mapping);
		for (i = 0; i < got; i++) {
			vm_page_dirty(pages[i]);
			vm_page_unwire(pages[i], PQ_ACTIVE);
		}
		VM_OBJECT_WUNLOCK(mapping);
		if (got != need)
			return -EINVAL;
		at += got;
		if (!cold)
			maybe_yield();
	}
	return 0;
}
#endif
