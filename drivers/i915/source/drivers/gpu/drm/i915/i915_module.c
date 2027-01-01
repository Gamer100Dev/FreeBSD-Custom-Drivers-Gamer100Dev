/*
 * SPDX-License-Identifier: MIT
 *
 * Copyright © 2021 Intel Corporation
 */

#include <drm/drm_drv.h>

#include "gem/i915_gem_context.h"
#include "gem/i915_gem_object.h"
#include "i915_active.h"
#include "i915_driver.h"
#include "i915_params.h"
#include "i915_pci.h"
#include "i915_perf.h"
#include "i915_request.h"
#include "i915_scheduler.h"
#include "i915_selftest.h"
#include "i915_vma.h"
#include "i915_vma_resource.h"

#ifdef __FreeBSD__
/*
 * intel_graphics_stolen_* are defined in sys/dev/pci/pcivar.h
 * and set at early boot from machdep.c. Copy over the values
 * here to a Linux resource struct.
 */
struct resource intel_graphics_stolen_res;
#endif

static int i915_check_nomodeset(void)
{
	bool use_kms = true;

	/*
	 * Enable KMS by default, unless explicitly overriden by
	 * either the i915.modeset parameter or by the
	 * nomodeset boot option.
	 */

	if (i915_modparams.modeset == 0)
		pr_warn("i915.modeset=0 is deprecated. Please use the 'nomodeset' kernel parameter instead.\n");
	else if (i915_modparams.modeset != -1)
		pr_warn("i915.modeset=%d is deprecated. Please remove it and the 'nomodeset' kernel parameter instead.\n",
			i915_modparams.modeset);

	if (i915_modparams.modeset == 0)
		use_kms = false;

	if (drm_firmware_drivers_only() && i915_modparams.modeset == -1)
		use_kms = false;

	if (!use_kms) {
		DRM_DEBUG_DRIVER("KMS disabled.\n");
		return -ENODEV;
	}

	return 0;
}

#ifdef __FreeBSD__
#include "i915_zone.h"
#include "i915_cpu_array.h"

struct taskqueue *i915_reap_queue;
static MALLOC_DEFINE(M_I915ZONE, "i915zone", "i915 UMA descriptors");

static MALLOC_DEFINE(M_I915ARRAY, "i915array", "i915 CPU arrays");
static struct task array_reap;
static uintptr_t array_pending;

void *i915_cpu_grow(void *ptr, size_t size)
{
	if (ptr && size <= malloc_usable_size(ptr))
		return ptr;
	return realloc(ptr, MAX(size, sizeof(uintptr_t)), M_I915ARRAY, M_WAITOK);
}

void i915_cpu_free(void *ptr)
{
	uintptr_t head;

	if (!ptr)
		return;
	if (!curthread->td_critnest) {
		free(ptr, M_I915ARRAY);
		return;
	}
	head = atomic_load_acq_ptr(&array_pending);
	do {
		*(uintptr_t *)ptr = head;
	} while (!atomic_fcmpset_rel_ptr(&array_pending, &head, (uintptr_t)ptr));
	if (!head)
		taskqueue_enqueue(i915_reap_queue, &array_reap);
}

static void i915_array_reap(void *arg, int pending)
{
	uintptr_t item = atomic_swap_ptr(&array_pending, 0);

	while (item) {
		uintptr_t next = *(uintptr_t *)item;

		free((void *)item, M_I915ARRAY);
		item = next;
	}
}

static int i915_reap_init(void)
{
	int error;

	TASK_INIT(&array_reap, 0, i915_array_reap, NULL);
	i915_reap_queue = taskqueue_create_fast("i915_reap", M_WAITOK,
					taskqueue_thread_enqueue, &i915_reap_queue);
	if (!i915_reap_queue)
		return -ENOMEM;
	error = taskqueue_start_threads(&i915_reap_queue, 1, PWAIT, "i915_reap");
	if (error) {
		taskqueue_free(i915_reap_queue);
		i915_reap_queue = NULL;
	}
	return -error;
}

static void i915_reap_fini(void)
{
	taskqueue_drain(i915_reap_queue, &array_reap);
	KASSERT(array_pending == 0, ("i915 CPU arrays pending"));
	taskqueue_free(i915_reap_queue);
	i915_reap_queue = NULL;
}

static void i915_zone_reap(void *arg, int pending)
{
	struct i915_zone *z = arg;
	uintptr_t item, next;

	item = atomic_swap_ptr(&z->pending, 0);
	while (item) {
		next = *(uintptr_t *)item;
		uma_zfree(z->zone, (void *)item);
		item = next;
	}
}

struct i915_zone *i915_zone_new(const char *name, size_t size, int align)
{
	struct i915_zone *z;

	z = malloc(sizeof(*z), M_I915ZONE, M_WAITOK | M_ZERO);
	z->zone = uma_zcreate(name, MAX(size, sizeof(uintptr_t)),
			      NULL, NULL, NULL, NULL, align, 0);
	if (!z->zone) {
		free(z, M_I915ZONE);
		return NULL;
	}
	TASK_INIT(&z->reap, 0, i915_zone_reap, z);
	return z;
}

void i915_zone_destroy(struct i915_zone *z)
{
	/* Module exit unregisters the PCI driver before destroying any zone. */
	rcu_barrier();
	taskqueue_drain(i915_reap_queue, &z->reap);
	KASSERT(z->pending == 0, ("i915 UMA pending frees"));
	uma_zdestroy(z->zone);
	free(z, M_I915ZONE);
}
#endif

static const struct {
   int (*init)(void);
   void (*exit)(void);
} init_funcs[] = {
	{ .init = i915_check_nomodeset },
#ifdef __FreeBSD__
	{ .init = i915_defer_init, .exit = i915_defer_fini },
	{ .init = i915_reap_init, .exit = i915_reap_fini },
	{ .init = i915_px_init, .exit = i915_px_fini },
#endif
	{ .init = i915_active_module_init,
	  .exit = i915_active_module_exit },
	{ .init = i915_context_module_init,
	  .exit = i915_context_module_exit },
	{ .init = i915_gem_context_module_init,
	  .exit = i915_gem_context_module_exit },
	{ .init = i915_objects_module_init,
	  .exit = i915_objects_module_exit },
	{ .init = i915_request_module_init,
	  .exit = i915_request_module_exit },
	{ .init = i915_scheduler_module_init,
	  .exit = i915_scheduler_module_exit },
	{ .init = i915_vma_module_init,
	  .exit = i915_vma_module_exit },
	{ .init = i915_vma_resource_module_init,
	  .exit = i915_vma_resource_module_exit },
#ifdef __FreeBSD__
	{ .init = i915_completion_start, .exit = i915_defer_quiesce },
#endif
	{ .init = i915_mock_selftests },
	{ .init = i915_pmu_init,
	  .exit = i915_pmu_exit },
	{ .init = i915_pci_register_driver,
#ifndef DRM_NATIVE_FREEBSD
	  .exit = i915_pci_unregister_driver
#endif
	  },
#ifdef __linux__
	{ .init = i915_perf_sysctl_register,
	  .exit = i915_perf_sysctl_unregister },
#endif
};
static int init_progress;

static int __init i915_init(void)
{
	int err, i;

#ifdef __FreeBSD__
#if defined(__amd64__)
	intel_graphics_stolen_res = (struct resource)
		DEFINE_RES_MEM(intel_graphics_stolen_base,
		    intel_graphics_stolen_size);
	DRM_INFO("Got Intel graphics stolen memory base 0x%x, size 0x%x\n",
	    intel_graphics_stolen_res.start,
	    resource_size(&intel_graphics_stolen_res));
#endif
#endif

	for (i = 0; i < ARRAY_SIZE(init_funcs); i++) {
		err = init_funcs[i].init();
		if (err < 0) {
			while (i--) {
				if (init_funcs[i].exit)
					init_funcs[i].exit();
			}
			return err;
		} else if (err > 0) {
			/*
			 * Early-exit success is reserved for things which
			 * don't have an exit() function because we have no
			 * idea how far they got or how to partially tear
			 * them down.
			 */
			WARN_ON(init_funcs[i].exit);
			break;
		}
	}

	init_progress = i;

	return 0;
}

static void __exit i915_exit(void)
{
	int i;

	for (i = init_progress - 1; i >= 0; i--) {
		GEM_BUG_ON(i >= ARRAY_SIZE(init_funcs));
		if (init_funcs[i].exit)
			init_funcs[i].exit();
	}
}

#ifdef __linux__
module_init(i915_init);
module_exit(i915_exit);
#endif

MODULE_AUTHOR("Tungsten Graphics, Inc.");
MODULE_AUTHOR("Intel Corporation");

MODULE_DESCRIPTION(DRIVER_DESC);
MODULE_LICENSE("GPL and additional rights");

/* BSD stuff */
#ifdef __FreeBSD__
static int
intel_modevent(module_t m, int event, void *arg)
{
	int error;
	switch (event) {
	case MOD_LOAD:
		return -i915_init();
	case MOD_UNLOAD:
		error = i915_bus_unregister();
		if (error)
			return error;
		i915_exit();
		return 0;
	case MOD_QUIESCE:
	case MOD_SHUTDOWN:
		return 0;
	default:
		return EOPNOTSUPP;
	}
}
static moduledata_t intel_module = { "i915kms", intel_modevent, NULL };
/*
 * The DRM core sets up jobs and devfs at SI_SUB_ROOT_CONF - 1.
 * Registering our newbus driver at SI_SUB_DRIVERS lets the initial PCI
 * enumeration attach us before drm_dev_init() can succeed. Register
 * after DRM and interrupt configuration, still before root mount.
 * Dynamic loads use the same MOD_LOAD and teardown paths.
 */
DECLARE_MODULE(i915kms, intel_module, SI_SUB_ROOT_CONF, SI_ORDER_FIRST);
MODULE_DEPEND(i915kms, drmn, 2, 2, 2);
MODULE_DEPEND(i915kms, ttm, 1, 1, 1);
MODULE_DEPEND(i915kms, agp, 1, 1, 1);
MODULE_DEPEND(i915kms, fbreclaim, 1, 1, 1);
MODULE_DEPEND(i915kms, dmabuf, 1, 1, 1);
MODULE_DEPEND(i915kms, firmware, 1, 1, 1);
#ifdef CONFIG_DEBUG_FS
MODULE_DEPEND(i915kms, lindebugfs, 1, 1, 1);
#endif
#endif
