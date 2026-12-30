// SPDX-License-Identifier: GPL-2.0-only
/*
 * dma-fence-util: misc functions for dma_fence objects
 *
 * Copyright (C) 2022 Advanced Micro Devices, Inc.
 * Authors:
 *	Christian König <christian.koenig@amd.com>
 */

#include <linux/dma-fence.h>
#include <linux/dma-fence-array.h>
#include <linux/dma-fence-chain.h>
#include <linux/dma-fence-unwrap.h>
#include "dma-buf-private.h"
#include <sys/malloc.h>
MALLOC_DECLARE(M_DMABUF);
#include <linux/sort.h>

#ifdef __FreeBSD__
#include <linux/export.h>
#endif

/* Internal helper to start new array iteration, don't use directly */
static struct dma_fence *
__dma_fence_unwrap_array(struct dma_fence_unwrap *cursor)
{
	cursor->array = dma_fence_chain_contained(cursor->chain);
	cursor->index = 0;
	return dma_fence_array_first(cursor->array);
}

/**
 * dma_fence_unwrap_first - return the first fence from fence containers
 * @head: the entrypoint into the containers
 * @cursor: current position inside the containers
 *
 * Unwraps potential dma_fence_chain/dma_fence_array containers and return the
 * first fence.
 */
struct dma_fence *dma_fence_unwrap_first(struct dma_fence *head,
					 struct dma_fence_unwrap *cursor)
{
	cursor->chain = dma_fence_get(head);
	return __dma_fence_unwrap_array(cursor);
}
EXPORT_SYMBOL_GPL(dma_fence_unwrap_first);

/**
 * dma_fence_unwrap_next - return the next fence from a fence containers
 * @cursor: current position inside the containers
 *
 * Continue unwrapping the dma_fence_chain/dma_fence_array containers and return
 * the next fence from them.
 */
struct dma_fence *dma_fence_unwrap_next(struct dma_fence_unwrap *cursor)
{
	struct dma_fence *tmp;

	++cursor->index;
	tmp = dma_fence_array_next(cursor->array, cursor->index);
	if (tmp)
		return tmp;

	cursor->chain = dma_fence_chain_walk(cursor->chain);
	return __dma_fence_unwrap_array(cursor);
}
EXPORT_SYMBOL_GPL(dma_fence_unwrap_next);


static int fence_cmp(const void *_a, const void *_b)
{
	struct dma_fence *a = *(struct dma_fence **)_a;
	struct dma_fence *b = *(struct dma_fence **)_b;

	if (a->context < b->context)
		return -1;
	else if (a->context > b->context)
		return 1;

	if (dma_fence_is_later(b, a))
		return 1;
	else if (dma_fence_is_later(a, b))
		return -1;

	return 0;
}

/* Implementation for the dma_fence_merge() marco, don't use directly */
struct dma_fence *__dma_fence_unwrap_merge(unsigned int num_fences,
					   struct dma_fence **fences,
					   struct dma_fence_unwrap *iter)
{
	struct dma_fence_array *result;
	struct dma_fence *tmp, *local[8], **array = local;
	ktime_t timestamp = ns_to_ktime(0);
	unsigned i, j, count = 0, capacity = nitems(local);

	/* Take a reference while the iterator holds each container. Short
	 * merges need no temporary allocation and no second chain walk. */
	for (i = 0; i < num_fences; ++i) {
		dma_fence_unwrap_for_each(tmp, &iter[i], fences[i]) {
			if (dma_fence_is_signaled(tmp)) {
				ktime_t t = dma_fence_timestamp(tmp);

				if (ktime_after(t, timestamp))
					timestamp = t;
				continue;
			}
			if (count == capacity) {
				struct dma_fence **next;

				if (capacity > INT_MAX / (2 * sizeof(*next)))
					goto fail_cursor;
				capacity *= 2;
				next = mallocarray(capacity, sizeof(*next),
				    M_DMABUF, M_WAITOK);
				if (!next)
					goto fail_cursor;
				memcpy(next, array, count * sizeof(*next));
				if (array != local)
					free(array, M_DMABUF);
				array = next;
			}
			array[count++] = dma_fence_get(tmp);
		}
	}
	if (!count)
		return dma_fence_allocate_private_stub(timestamp);
	if (count > 1)
		sort(array, count, sizeof(*array), fence_cmp, NULL);

	/* Retain the latest fence in each timeline. */
	j = 0;
	for (i = 1; i < count; i++) {
		if (array[i]->context == array[j]->context)
			dma_fence_put(array[i]);
		else
			array[++j] = array[i];
	}
	count = j + 1;
	if (count == 1) {
		tmp = array[0];
	} else {
		result = dma_fence_array_pack(count, array);
		if (!result)
			goto fail;
		tmp = &result->base;
	}
	goto out;

fail_cursor:
	dma_fence_put(iter[i].chain);
fail:
	while (count)
		dma_fence_put(array[--count]);
	tmp = NULL;
out:
	if (array != local)
		free(array, M_DMABUF);
	return tmp;
}
EXPORT_SYMBOL_GPL(__dma_fence_unwrap_merge);
