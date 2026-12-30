/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/bus.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <machine/bus.h>
#include <drm/drm_busdma.h>

/* The attachment owns the PCI tag, the table owns one map. Keep a
 * single segment per input extent so page offsets and chained lists
 * remain stable for the lifetime of the mapping. */
static bus_dmasync_op_t
drm_sync_op(enum dma_data_direction dir, bool before)
{
	bus_dmasync_op_t op = 0;

	if (dir != DMA_TO_DEVICE)
		op |= before ? BUS_DMASYNC_PREREAD : BUS_DMASYNC_POSTREAD;
	if (dir != DMA_FROM_DEVICE)
		op |= before ? BUS_DMASYNC_PREWRITE : BUS_DMASYNC_POSTWRITE;
	return op;
}

static void
drop_map(struct linux_dma_priv *owner, bus_dmamap_t map)
{
	bus_dmamap_unload(owner->dmat, map);
	mtx_lock(&owner->lock);
	bus_dmamap_destroy(owner->dmat, map);
	mtx_unlock(&owner->lock);
}

int
drm_busdma_load(struct device *dev, struct scatterlist *head, unsigned count,
    enum dma_data_direction dir, unsigned long attrs)
{
	struct linux_dma_priv *owner = dev->dma_priv;
	struct scatterlist *sg;
	bus_dmamap_t map;
	unsigned i;
	int error;

	if (!owner || !owner->dmat || !head || !count || count > INT_MAX ||
	    dir == DMA_NONE)
		return 0;
	mtx_lock(&owner->lock);
	error = bus_dmamap_create(owner->dmat, BUS_DMA_NOWAIT, &map);
	mtx_unlock(&owner->lock);
	if (error)
		return 0;

	for_each_sg(head, sg, count, i) {
		bus_dma_segment_t seg;
		int last = -1;

		if (!sg || !sg->length)
			goto rollback;
		error = _bus_dmamap_load_phys(owner->dmat, map, sg_phys(sg),
		    sg->length, BUS_DMA_NOWAIT, &seg, &last);
		if (error || last != 0 || seg.ds_len != sg->length ||
		    seg.ds_addr > owner->dma_mask ||
		    seg.ds_len - 1 > owner->dma_mask - seg.ds_addr)
			goto rollback;
		sg_dma_address(sg) = seg.ds_addr;
		sg->dma_length = seg.ds_len;
	}
	if (i != count)
		goto rollback;
	if (!(attrs & DMA_ATTR_SKIP_CPU_SYNC))
		bus_dmamap_sync(owner->dmat, map, drm_sync_op(dir, true));
	head->dma_map = map;
	return count;

rollback:
	drop_map(owner, map);
	count = i;
	for_each_sg(head, sg, count, i) {
		sg_dma_address(sg) = 0;
		sg->dma_length = 0;
	}
	head->dma_map = NULL;
	return 0;
}

void
drm_busdma_unload(struct device *dev, struct scatterlist *head,
    unsigned count __unused, enum dma_data_direction dir, unsigned long attrs)
{
	struct linux_dma_priv *owner = dev->dma_priv;
	bus_dmamap_t map = head->dma_map;

	/* A NULL map is valid for some direct busdma implementations. */
	if (!(attrs & DMA_ATTR_SKIP_CPU_SYNC))
		bus_dmamap_sync(owner->dmat, map, drm_sync_op(dir, false));
	drop_map(owner, map);
	head->dma_map = NULL;
}
