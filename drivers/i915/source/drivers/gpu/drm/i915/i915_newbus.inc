/* SPDX-License-Identifier: MIT */
/* The child of vgapci owns all of its adapter state. Keep the PCI
 * descriptor first for existing bus callbacks that read the softc. */
#include <linux/dma-private.h>
#include <sys/module.h>
#include "../../../../reclaim/fb_parent.h"
#undef pci_get_class
#undef pci_get_slot
#undef malloc
#undef free
struct intel_adapter {
	struct pci_dev pci;
	struct pci_bus bus;
	struct linux_dma_priv dma;
	void *old_ivars;
	char path[40];
	bool removing;
};

static const struct pci_device_id *
intel_match(device_t child)
{
	device_t hw = device_get_parent(child);
	const struct pci_device_id *id;
	unsigned cls;

	if (!hw || pci_get_function(hw) != 0)
		return NULL;
	cls = (pci_get_class(hw) << 16) | (pci_get_subclass(hw) << 8) |
	    pci_get_progif(hw);
	for (id = pciidlist; id->vendor; ++id) {
		if (id->vendor != pci_get_vendor(hw) || id->device != pci_get_device(hw))
			continue;
		if (id->subvendor != UINT32_MAX && id->subvendor != pci_get_subvendor(hw))
			continue;
		if (id->subdevice != UINT32_MAX && id->subdevice != pci_get_subdevice(hw))
			continue;
		if ((cls ^ id->class) & id->class_mask)
			continue;
		return id;
	}
	return NULL;
}

static int
intel_bus_probe(device_t dev)
{
	if (!intel_match(dev))
		return ENXIO;
	device_set_desc(dev, "Intel graphics");
	return BUS_PROBE_DEFAULT;
}

static int
intel_bus_release(device_t dev)
{
	struct intel_adapter *a = device_get_softc(dev);
	struct pci_dev *p = &a->pci;
	int error;

	if (kref_read(&p->dev.kobj.kref) != 1 ||
	    !list_empty(&p->dev.irqents) || !TAILQ_EMPTY(&p->mmio) ||
	    !pctrie_is_empty(&a->dma.ptree))
		return EBUSY;
	while (!list_empty(&p->dev.devres_head)) {
		struct devres *r = list_first_entry(&p->dev.devres_head, struct devres, entry);
		if (!r->type)
			return EBUSY;
		list_del_init(&r->entry);
		r->undo(r->arg);
		free(r, r->type);
	}
	if (a->dma.dmat_coherent) {
		error = bus_dma_tag_destroy(a->dma.dmat_coherent);
		if (error)
			return error;
		a->dma.dmat_coherent = NULL;
	}
	if (a->dma.dmat) {
		error = bus_dma_tag_destroy(a->dma.dmat);
		if (error)
			return error;
		a->dma.dmat = NULL;
	}
	mtx_destroy(&a->dma.lock);
	mtx_destroy(&p->dev.devres_lock);
	mtx_destroy(&p->pcie_cap_lock);
	free(p->msi_desc, M_DEVBUF);
	device_set_ivars(dev, a->old_ivars);
	return 0;
}

static struct pci_driver intel_bus_driver;
static int
intel_bus_attach(device_t dev)
{
	const struct pci_device_id *id = intel_match(dev);
	device_t hw = device_get_parent(dev);
	struct intel_adapter *a = device_get_softc(dev);
	struct pci_dev *p = &a->pci;
	rman_res_t irq, count;
	int n, error;

	if (!id || !device_get_ivars(hw))
		return ENXIO;
	a->old_ivars = device_get_ivars(dev);
	device_set_ivars(dev, device_get_ivars(hw));
	p->vendor = pci_get_vendor(hw);
	p->device = pci_get_device(hw);
	p->subsystem_vendor = pci_get_subvendor(hw);
	p->subsystem_device = pci_get_subdevice(hw);
	p->revision = pci_get_revid(hw);
	p->class = pci_get_class(hw);
	p->devfn = PCI_DEVFN(pci_get_slot(hw), pci_get_function(hw));
	p->pdrv = &intel_bus_driver;
	p->bus = &a->bus;
	a->bus.number = pci_get_bus(hw);
	a->bus.domain = pci_get_domain(hw);
	a->bus.self = p;
	snprintf(a->path, sizeof(a->path), "%04x:%02x:%02x.%u",
	    a->bus.domain, a->bus.number, pci_get_slot(hw), pci_get_function(hw));
	p->path_name = a->path;
	p->dev.bsddev = dev;
	kobject_init(&p->dev.kobj, NULL);
	p->dev.kobj.name = __DECONST(char *, device_get_nameunit(dev));
	p->irq = p->dev.irq = bus_get_resource(hw, SYS_RES_IRQ, 0,
	    &irq, &count) == 0 ? (unsigned)irq : LINUX_IRQ_INVALID;
	n = pci_msi_count(hw);
	if (n > 0)
		p->msi_desc = mallocarray(n, sizeof(*p->msi_desc), M_DEVBUF,
		    M_WAITOK | M_ZERO);
	TAILQ_INIT(&p->mmio);
	INIT_LIST_HEAD(&p->links);
	INIT_LIST_HEAD(&p->dev.irqents);
	INIT_LIST_HEAD(&p->dev.devres_head);
	spin_lock_init(&p->dev.devres_lock);
	spin_lock_init(&p->pcie_cap_lock);
	mtx_init(&a->dma.lock, "intel dma", NULL, MTX_DEF);
	pctrie_init(&a->dma.ptree);
	p->dev.dma_priv = &a->dma;
	/* Use the hardware's advertised streaming mask from the outset.
	 * The regular probe refines coherent addressing before first use. */
	const struct intel_device_info *info = (void *)id->driver_data;
	error = i915_dma_limit(&p->dev, DMA_BIT_MASK(info->dma_mask_size), false);
	if (!error)
		error = i915_dma_limit(&p->dev, DMA_BIT_MASK(32), true);
	if (!error)
		error = i915_pci_probe(p, id);
	if (!error)
		return 0;
	int cleanup = intel_bus_release(dev);
	if (cleanup)
		device_printf(dev, "probe %d cleanup %d\n", error, cleanup);
	return error < 0 ? -error : error;
}

static int
intel_bus_detach(device_t dev)
{
	struct intel_adapter *a = device_get_softc(dev);
	if (!a->removing) {
		a->removing = true;
		i915_pci_remove(&a->pci);
	}
	return intel_bus_release(dev);
}

static int
intel_bus_suspend(device_t dev)
{
	struct intel_adapter *a = device_get_softc(dev);
	struct device *node = &a->pci.dev;
	const struct dev_pm_ops *pm = &i915_pm_ops;
	int error;

	if (a->removing)
		return EBUSY;
	error = pm->prepare(node);
	if (error < 0)
		return -error;
	error = pm->suspend(node);
	if (!error) {
		error = pm->suspend_late(node);
		if (error) {
			int restore = pm->resume(node);
			if (restore)
				device_printf(dev, "resume rollback %d\n", restore);
		}
	}
	if (error)
		(pm->complete)(node);
	else
		WRITE_ONCE(node->power.lkpi_suspended, true);
	return -error;
}

static int
intel_bus_resume(device_t dev)
{
	struct intel_adapter *a = device_get_softc(dev);
	struct device *node = &a->pci.dev;
	const struct dev_pm_ops *pm = &i915_pm_ops;
	int error;

	if (a->removing)
		return EBUSY;
	WRITE_ONCE(node->power.lkpi_suspended, false);
	error = pm->resume_early(node);
	if (!error)
		error = pm->resume(node);
	if (!error)
		(pm->complete)(node);
	else
		WRITE_ONCE(node->power.lkpi_suspended, true);
	return -error;
}

static int
intel_bus_shutdown(device_t dev)
{
	struct intel_adapter *a = device_get_softc(dev);
	if (!a->removing)
		i915_pci_shutdown(&a->pci);
	return 0;
}

static device_method_t intel_methods[] = {
	DEVMETHOD(device_probe, intel_bus_probe),
	DEVMETHOD(device_attach, intel_bus_attach),
	DEVMETHOD(device_detach, intel_bus_detach),
	DEVMETHOD(device_suspend, intel_bus_suspend),
	DEVMETHOD(device_resume, intel_bus_resume),
	DEVMETHOD(device_shutdown, intel_bus_shutdown),
	DEVMETHOD(bus_add_child, bus_generic_add_child),
	DEVMETHOD_END
};
static struct pci_driver intel_bus_driver = {
	.name = "drmn", .isdrm = true, .id_table = pciidlist,
	.bsddriver = { .name = "drmn", .methods = intel_methods,
	    .size = sizeof(struct intel_adapter) },
	.driver.pm = &i915_pm_ops,
};
static devclass_t intel_parent_class;
int
i915_pci_register_driver(void)
{
	int error;
	bus_topo_lock();
	devclass_t dc = devclass_create("vgapci");
	error = dc ? devclass_add_driver(dc, &intel_bus_driver.bsddriver,
	    BUS_PASS_DEFAULT, &intel_bus_driver.bsdclass) : ENXIO;
	if (!error)
		intel_parent_class = dc;
	bus_topo_unlock();
	return -error;
}

int
i915_bus_unregister(void)
{
	int error = 0;
	bus_topo_lock();
	if (intel_parent_class) {
		error = devclass_delete_driver(intel_parent_class, &intel_bus_driver.bsddriver);
		if (!error)
			intel_parent_class = NULL;
	}
	bus_topo_unlock();
	return error;
}
