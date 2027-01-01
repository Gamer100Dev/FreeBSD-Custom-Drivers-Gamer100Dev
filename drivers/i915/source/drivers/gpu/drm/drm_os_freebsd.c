
#include <drm/drm_exports.h>
#include <drm/drm_native_nodes.h>
#include <sys/cdefs.h>
__FBSDID("$FreeBSD$");

#include <drm/drm_device.h>
#include <drm/drm_file.h>
#include <drm/drm_ioctl.h>
#include <drm/drm_print.h>
#include <drm/drm_fb_helper.h>
#include <drm/drm_os_freebsd.h>

#include <sys/types.h>
#include <sys/bus.h>
#include <dev/agp/agpreg.h>
#include <dev/pci/pcireg.h>
#include <sys/reboot.h>
#include <sys/fbio.h>
#include <dev/vt/vt.h>
#include <dev/iicbus/iicbus.h>
#include <dev/iicbus/iiconf.h>

#include <vm/vm_phys.h>

#include <linux/cdev.h>
#include <linux/fb.h>
#undef fb_info
#undef cdev

MALLOC_DEFINE(DRM_MEM_DRIVER, "drm_driver", "DRM DRIVER Data Structures");

SYSCTL_NODE(_dev, OID_AUTO, drm, CTLFLAG_RW, 0, "DRM args (compat)");
SYSCTL_LONG(_dev_drm, OID_AUTO, __drm_debug, CTLFLAG_RWTUN, &__drm_debug, 0, "drm debug flags (compat)");
SYSCTL_NODE(_hw, OID_AUTO, dri, CTLFLAG_RW, 0, "DRI args");
SYSCTL_LONG(_hw_dri, OID_AUTO, __drm_debug, CTLFLAG_RWTUN, &__drm_debug, 0, "drm debug flags");
int skip_ddb;
SYSCTL_INT(_dev_drm, OID_AUTO, skip_ddb, CTLFLAG_RWTUN, &skip_ddb, 0, "go straight to dumping core (compat)");
SYSCTL_INT(_hw_dri, OID_AUTO, skip_ddb, CTLFLAG_RWTUN, &skip_ddb, 0, "go straight to dumping core");
#if defined(DRM_DEBUG_LOG_ALL)
int drm_debug_persist = 1;
#else
int drm_debug_persist = 0;
#endif
SYSCTL_INT(_dev_drm, OID_AUTO, drm_debug_persist, CTLFLAG_RWTUN, &drm_debug_persist, 0, "keep drm debug flags post-load (compat)");
SYSCTL_INT(_hw_dri, OID_AUTO, drm_debug_persist, CTLFLAG_RWTUN, &drm_debug_persist, 0, "keep drm debug flags post-load");

static struct callout reset_debug_log_handle;

static void
clear_debug_func(void *arg __unused)
{
	__drm_debug = 0;
}

void
cancel_reset_debug_log(void)
{
	callout_stop(&reset_debug_log_handle);
}

static void
reset_debug_log(void)
{
	if (drm_debug_persist)
		return;

	if (!callout_pending(&reset_debug_log_handle))
		callout_reset(&reset_debug_log_handle, 10*hz, clear_debug_func, NULL);
}

static int
sysctl_pci_id(SYSCTL_HANDLER_ARGS)
{
	uint16_t vid = arg2 & 0xFFFF;
	uint16_t pid = (arg2 >> 16) & 0xFFFF;
	char buf[32];

	snprintf(buf, sizeof(buf), "%x:%x", vid, pid);
	return (sysctl_handle_string(oidp, buf, sizeof(buf), req));
}

int
register_fictitious_range(struct drm_device *ddev, vm_paddr_t base, size_t size)
{
	int ret;
	bool frozen;

	if (base == 0 || size == 0 || base + size < base)
		return EINVAL;
	if (ddev->fictitious_range_registered)
		return EBUSY;
	frozen = drm_vt_freeze_range(base, size);
	ret = vm_phys_fictitious_reg_range(base, base + size,
#ifdef VM_MEMATTR_WRITE_COMBINING
					   VM_MEMATTR_WRITE_COMBINING
#else
					   VM_MEMATTR_UNCACHEABLE
#endif
	    );
	if (ret == 0)
		ddev->fictitious_range_registered = true;
	else if (frozen)
		vt_unfreeze_main_vd();

	return (ret);
}

void
unregister_fictitious_range(struct drm_device *ddev, vm_paddr_t base, size_t size)
{
	if (ddev->fictitious_range_registered) {
		ddev->fictitious_range_registered = false;
		vm_phys_fictitious_unreg_range(base, base + size);
		vt_unfreeze_main_vd();
	}
}

/* Framebuffer related code */

extern struct cdevsw drm_devsw;
extern bool drm_devfs_busy(void);
static struct cdev *drm_nodes[256];

void
drm_nodes_destroy(void)
{
	for (unsigned i = nitems(drm_nodes); i != 0; i--) {
		struct cdev *node = drm_nodes[i - 1];

		if (node) {
			drm_nodes[i - 1] = NULL;
			destroy_dev(node);
		}
	}
}

int
drm_nodes_create(const struct file_operations *ops, uid_t uid, gid_t gid,
    int mode)
{
	struct make_dev_args args;
	int error;

	if (drm_nodes[0])
		return -EBUSY;
	for (unsigned i = 0; i < nitems(drm_nodes); i++) {
		struct cdev *node;
		make_dev_args_init(&args);
		args.mda_flags = MAKEDEV_WAITOK | MAKEDEV_CHECKNAME;
		args.mda_devsw = &drm_devsw;
		args.mda_uid = uid;
		args.mda_gid = gid;
		args.mda_mode = mode;
		args.mda_si_drv1 = __DECONST(void *, ops);
		error = make_dev_s(&args, &node, "drm/%u", i);
		if (error) {
			drm_nodes_destroy();
			return -error;
		}
		drm_nodes[i] = node;
	}
	return 0;
}

int
drm_dev_alias(struct device *ldev, struct drm_minor *minor, const char *minor_str)
{
	struct sysctl_oid_list *oid_list;
	struct sysctl_ctx_list *ctx_list;
	struct cdev *cdevp;
	struct sysctl_oid *node;
	device_t dev = ldev->parent->bsddev;
	char buf[32];
	u32 tmp;

	MPASS(dev != NULL);
	ctx_list = device_get_sysctl_ctx(dev);
	snprintf(buf, sizeof(buf), "%d", minor->index);
	node = SYSCTL_ADD_NODE(ctx_list, SYSCTL_STATIC_CHILDREN(_dev_drm), OID_AUTO, buf,
	    CTLFLAG_RD, NULL, "DRM properties");
	if (!node)
		return -ENOMEM;
	oid_list = SYSCTL_CHILDREN(node);
	tmp = pci_get_vendor(dev) + ((u32)pci_get_device(dev) << 16);
	SYSCTL_ADD_PROC(ctx_list, oid_list, OID_AUTO, "PCI_ID",
	    CTLTYPE_STRING | CTLFLAG_RD, NULL, tmp,
	    sysctl_pci_id, "A", "PCI vendor and device ID");
	SYSCTL_ADD_INT(ctx_list, oid_list, OID_AUTO, "type",
	    CTLFLAG_RD, NULL, minor->type,
	    "DRM minor type (0=primary, 2=render)");

	/*
	 * FreeBSD won't automaticaly create the corresponding device
	 * node as linux must so we find the corresponding one created by
	 * register_chrdev in drm_drv.c and alias it.
	 */
	snprintf(buf, sizeof(buf), "dri/%s", minor_str);
	if ((unsigned)minor->index >= nitems(drm_nodes))
		return -ENXIO;
	cdevp = drm_nodes[minor->index];
	if (cdevp == NULL)
		return (-ENXIO);
	/* The cdev lives from chrdev registration through unregister. Its
	 * first driver slot belongs to the file adapter. Reserve only the
	 * unused second slot, with no dangling pointer across detach. */
	uintptr_t token = (uintptr_t)minor->index + 1;
	volatile uintptr_t *slot = (volatile uintptr_t *)&cdevp->si_drv2;
	if (atomic_cmpset_rel_ptr(slot, 0, token)) {
		struct cdev *alias;
		int error;

		error = make_dev_alias_p(MAKEDEV_WAITOK | MAKEDEV_CHECKNAME,
		    &alias, cdevp, buf, minor->index);
		if (error) {
			atomic_cmpset_rel_ptr(slot, token, 0);
			return -error;
		}
	} else if (atomic_load_acq_ptr(slot) != token) {
		return -EBUSY;
	}
	minor->bsd_device = cdevp;
	reset_debug_log();
	return (0);
}

static int
drm_modevent(module_t mod, int type, void *data)
{
	switch (type) {
	case MOD_LOAD:
		TUNABLE_LONG_FETCH("drm.debug", &__drm_debug);
		callout_init(&reset_debug_log_handle, 1);
		break;
	case MOD_QUIESCE:
		return (drm_devfs_busy() || drm_syncobj_exports_busy()) ? EBUSY : 0;
	case MOD_UNLOAD:
		if ((drm_devfs_busy() || drm_syncobj_exports_busy()))
			return EBUSY;
		callout_drain(&reset_debug_log_handle);
		rcu_barrier();
		break;
	}
	return (0);
}

static moduledata_t drm_mod = {
	"drmn",
	drm_modevent,
	0
};

DECLARE_MODULE(drmn, drm_mod, SI_SUB_DRIVERS, SI_ORDER_FIRST);
MODULE_VERSION(drmn, 2);
#ifdef CONFIG_AGP
MODULE_DEPEND(drmn, agp, 1, 1, 1);
#endif
DRIVER_MODULE(iicbus, drmn, iicbus_driver, NULL, NULL);
DRIVER_MODULE(acpi_iicbus, drmn, acpi_iicbus_driver, NULL, NULL);
MODULE_DEPEND(drmn, iicbus, IICBUS_MINVER, IICBUS_PREFVER, IICBUS_MAXVER);
MODULE_DEPEND(drmn, iic, 1, 1, 1);
MODULE_DEPEND(drmn, iicbb, IICBB_MINVER, IICBB_PREFVER, IICBB_MAXVER);
MODULE_DEPEND(drmn, pci, 1, 1, 1);
MODULE_DEPEND(drmn, mem, 1, 1, 1);
MODULE_DEPEND(drmn, fbreclaim, 1, 1, 1);
MODULE_DEPEND(drmn, dmabuf, 1, 1, 1);
#ifdef CONFIG_DEBUG_FS
MODULE_DEPEND(drmn, lindebugfs, 1, 1, 1);
#endif
