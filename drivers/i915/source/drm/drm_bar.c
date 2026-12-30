/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/bus.h>
#include <sys/rman.h>
#include <linux/pci.h>
#include <drm/drm_bar.h>

/* newbus owns the reserved BAR for the lifetime of the PCI resource.
 * Do not cache across a BAR resize. Translate the host address and
 * report the size from the same reservation. */
struct drm_bar_extent
drm_bar_snapshot(struct pci_dev *pdev, unsigned index)
{
	struct drm_bar_extent extent = { 0 };
	device_t dev = pdev->dev.bsddev;
	struct pci_devinfo *info;
	struct resource_list_entry *entry;
	struct pci_map *bar;
	rman_res_t addr;
	int type, rid;

	if (index >= PCI_STD_NUM_BARS)
		return extent;
	if (pdev->pdrv && pdev->pdrv->isdrm)
		dev = device_get_parent(dev);
	info = device_get_ivars(dev);
	rid = PCIR_BAR(index);
	bar = pci_find_bar(dev, rid);
	if (!bar || !info)
		return extent;
	type = PCI_BAR_IO(bar->pm_value) ? SYS_RES_IOPORT : SYS_RES_MEMORY;
	entry = resource_list_find(&info->resources, type, rid);
	if (!entry && pci_reserve_map(device_get_parent(dev), dev, type,
	    &rid, 0, RM_MAX_END, 1, 1, 0))
		entry = resource_list_find(&info->resources, type, rid);
	if (!entry)
		return extent;
	if (bus_translate_resource(dev, type, entry->start, &addr)) {
		device_printf(dev, "cannot translate graphics BAR %u\n", index);
		return extent;
	}
	extent.base = addr;
	extent.bytes = entry->count;
	return extent;
}

/* Probe-only reads before uncore setup. Borrow a live reservation if
 * the device already owns one. Never release a borrowed resource. */
bool
drm_probe_bar0(struct pci_dev *pdev, uint32_t offset, uint32_t *value)
{
	struct pci_mmio_region *it;
	struct resource *res = NULL;
	device_t dev = pdev->dev.bsddev;
	int rid = PCIR_BAR(0);
	bool owned, ok;

	if (offset & 3)
		return false;
	TAILQ_FOREACH(it, &pdev->mmio, next) {
		if (it->type == SYS_RES_MEMORY && it->rid == rid) {
			res = it->res;
			break;
		}
	}
	owned = res == NULL;
	if (owned)
		res = bus_alloc_resource_any(dev, SYS_RES_MEMORY, &rid,
		    RF_ACTIVE | RF_SHAREABLE);
	if (!res)
		return false;
	ok = (uint64_t)offset + sizeof(*value) <= rman_get_size(res);
	if (ok)
		*value = bus_read_4(res, offset);
	if (owned)
		bus_release_resource(dev, SYS_RES_MEMORY, rid, res);
	return ok;
}
