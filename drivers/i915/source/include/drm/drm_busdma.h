/* SPDX-License-Identifier: MIT */
#ifndef DRM_BUSDMA_H
#define DRM_BUSDMA_H
#ifdef __FreeBSD__
#include <linux/dma-mapping.h>
#include <linux/dma-private.h>
#include <linux/scatterlist.h>
int drm_busdma_load(struct device *, struct scatterlist *, unsigned,
    enum dma_data_direction, unsigned long);
void drm_busdma_unload(struct device *, struct scatterlist *, unsigned,
    enum dma_data_direction, unsigned long);
static inline int
drm_busdma_table(struct device *dev, struct sg_table *table,
    enum dma_data_direction dir, unsigned long attrs)
{
	int n = drm_busdma_load(dev, table->sgl, table->orig_nents, dir, attrs);

	if (n <= 0)
		return -EIO;
	table->nents = n;
	return 0;
}
static inline void
drm_busdma_drop(struct device *dev, struct sg_table *table,
    enum dma_data_direction dir, unsigned long attrs)
{
	drm_busdma_unload(dev, table->sgl, table->orig_nents, dir, attrs);
}
#else
#define drm_busdma_load dma_map_sg_attrs
#define drm_busdma_unload dma_unmap_sg_attrs
#define drm_busdma_table dma_map_sgtable
#define drm_busdma_drop dma_unmap_sgtable
#endif
#endif
