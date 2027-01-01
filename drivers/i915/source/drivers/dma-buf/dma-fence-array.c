/*-
 * Copyright (c) 2022 Beckhoff Automation GmbH & Co. KG
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 */

#include <drm/drm_heap.h>
#include <sys/param.h>
#include "dma-buf-private.h"

#include <linux/dma-fence-array.h>
#include <linux/spinlock.h>

/* Only this fence subclass uses the bit. Set before publishing the array. */
#define DMA_ARRAY_PACKED_BIT DMA_FENCE_FLAG_USER_BITS
MALLOC_DECLARE(M_DMABUF);
extern struct taskqueue *dma_fence_tq;

static const char *
dma_fence_array_get_driver_name(struct dma_fence *fence)
{

	return ("dma_fence_array");
}

static const char *
dma_fence_array_get_timeline_name(struct dma_fence *fence)
{

	return ("unbound");
}

static void
dma_fence_array_work(void *arg, int pending)
{
	struct dma_fence_array *array;

	array = arg;

	dma_fence_signal(&array->base);
	dma_fence_put(&array->base);
}

static void
dma_fence_array_cb_func(struct dma_fence *f, struct dma_fence_cb *cb)
{
	struct dma_fence_array_cb *array_cb;

	array_cb = container_of(cb, struct dma_fence_array_cb, cb);
	if (atomic_dec_and_test(&array_cb->array->num_pending))
		taskqueue_enqueue(dma_fence_tq, &array_cb->array->work.irq_task);
	else
		dma_fence_put(&array_cb->array->base);
}

static bool
dma_fence_array_enable_signaling(struct dma_fence *fence)
{
	struct dma_fence_array *array;
	struct dma_fence_array_cb *cb;
	int i;

	array = to_dma_fence_array(fence);
	if (array == NULL)
		return (false);
	cb = array->callbacks;

	for (i = 0; i < array->num_fences; i++) {
		cb[i].array = array;
		dma_fence_get(&array->base);
		if (dma_fence_add_callback(array->fences[i], &cb[i].cb,
		    dma_fence_array_cb_func)) {
			dma_fence_put(&array->base);
			if (atomic_dec_and_test(&array->num_pending))
				return (false);
		}
	}

	return (true);
}

static bool
dma_fence_array_signaled(struct dma_fence *fence)
{
	struct dma_fence_array *array;

	array = to_dma_fence_array(fence);
	if (array == NULL)
		return (false);

	return (atomic_read(&array->num_pending) <= 0);
}

static void
dma_fence_array_release(struct dma_fence *fence)
{
	struct dma_fence_array *array;
	int i;

	array = to_dma_fence_array(fence);
	if (array == NULL)
		return;

	for (i = 0; i < array->num_fences; i++)
		dma_fence_put(array->fences[i]);

	if (!test_bit(DMA_ARRAY_PACKED_BIT, &array->base.flags))
		free(array->fences, M_DRMHEAP);
	dma_fence_free(fence);
}

struct dma_fence *
dma_fence_array_first(struct dma_fence *head)
{
	struct dma_fence_array *array;

	if (head == NULL)
		return (NULL);

	if ((array = to_dma_fence_array(head)) == NULL)
		return (head);

	if (array->num_fences > 0)
		return (array->fences[0]);

	return (NULL);
}

struct dma_fence *
dma_fence_array_next(struct dma_fence *head, unsigned int index)
{
	struct dma_fence_array *array;

	if (head == NULL)
		return (NULL);

	if ((array = to_dma_fence_array(head)) == NULL)
		return (NULL);

	if (index < array->num_fences)
		return (array->fences[index]);

	return (NULL);
}

static void
dma_fence_array_set_deadline(struct dma_fence *fence, ktime_t deadline)
{
	struct dma_fence_array *array;
	int i;

	array = to_dma_fence_array(fence);
	for (i = 0; i < array->num_fences; i++)
		dma_fence_set_deadline(array->fences[i], deadline);
}

const struct dma_fence_ops dma_fence_array_ops = {
	.get_driver_name = dma_fence_array_get_driver_name,
	.get_timeline_name = dma_fence_array_get_timeline_name,
	.enable_signaling = dma_fence_array_enable_signaling,
	.signaled = dma_fence_array_signaled,
	.release = dma_fence_array_release,
	.set_deadline = dma_fence_array_set_deadline,
};

struct dma_fence_array *
dma_fence_array_alloc(int num_fences)
{
	struct dma_fence_array *array;

	/* Both the containing fence (kfree_rcu) and the caller-owned
	 * vector transferred by native consumers must use M_DRMHEAP. */
	if (num_fences < 0 ||
	    (size_t)num_fences > (SIZE_MAX - sizeof(*array)) /
	    sizeof(array->callbacks[0]))
		return (NULL);
	array = malloc(struct_size(array, callbacks, num_fences),
	    M_DRMHEAP, M_WAITOK | M_ZERO);

	return (array);
}

void
dma_fence_array_init(struct dma_fence_array *array,
    int num_fences, struct dma_fence **fences,
    u64 context, unsigned seqno,
    bool signal_on_any)
{
	array->num_fences = num_fences;
	spin_lock_init(&array->lock);
	dma_fence_init(&array->base, &dma_fence_array_ops,
	  &array->lock, context, seqno);
	TASK_INIT(&array->work.irq_task, 0, dma_fence_array_work, array);
	atomic_set(&array->num_pending, signal_on_any ? 1 : num_fences);
	array->fences = fences;
}

/*
 * Internal all-of arrays own a vector placed after the callback records.
 * The caller transfers the references only on success. Keep the public
 * array constructor's external-vector ownership and generic RCU release.
 */
struct dma_fence_array *
dma_fence_array_pack(unsigned count, struct dma_fence **fences)
{
	struct dma_fence_array *array;
	struct dma_fence **vector;
	size_t stride, bytes;

	CTASSERT(sizeof(*array) % _Alignof(struct dma_fence *) == 0);
	CTASSERT(sizeof(array->callbacks[0]) % _Alignof(struct dma_fence *) == 0);
	stride = sizeof(array->callbacks[0]) + sizeof(*vector);
	if (count < 2 || count > (INT_MAX - sizeof(*array)) / stride)
		return (NULL);
	bytes = sizeof(*array) + count * stride;
	array = malloc(bytes, M_DRMHEAP, M_WAITOK | M_ZERO);
	if (array == NULL)
		return (NULL);
	vector = (struct dma_fence **)((char *)array + bytes -
	    count * sizeof(*vector));
	memcpy(vector, fences, count * sizeof(*vector));
	dma_fence_array_init(array, count, vector, dma_fence_context_alloc(1),
	    1, false);
	set_bit(DMA_ARRAY_PACKED_BIT, &array->base.flags);
	return (array);
}

/*
 * Create a custom fence array
 */
struct dma_fence_array *
dma_fence_array_create(int num_fences,
    struct dma_fence **fences,
    u64 context, unsigned seqno,
    bool signal_on_any)
{
	struct dma_fence_array *array;

	array = dma_fence_array_alloc(num_fences);
	if (!array)
		return (NULL);

	dma_fence_array_init(array, num_fences, fences, context, seqno,
	    signal_on_any);

	return (array);
}

/*
 * check if a fence is from the array subsclass
 */
bool dma_fence_is_array(struct dma_fence *fence)
{

	return (fence->ops == &dma_fence_array_ops);
}

/*
 * cast a fence to a dma_fence_array
 */
struct dma_fence_array *
to_dma_fence_array(struct dma_fence *fence)
{

	if (fence == NULL || !dma_fence_is_array(fence))
		return NULL;

	return (container_of(fence, struct dma_fence_array, base));
}
