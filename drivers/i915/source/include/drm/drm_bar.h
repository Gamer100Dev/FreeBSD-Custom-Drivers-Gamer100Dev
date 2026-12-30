/* SPDX-License-Identifier: MIT */
#ifndef DRM_FREEBSD_BAR_H
#define DRM_FREEBSD_BAR_H
#ifdef DRM_NATIVE_FREEBSD
#include <sys/param.h>
struct pci_dev;

struct drm_bar_extent {
	uint64_t base;
	uint64_t bytes;
};

struct drm_bar_extent drm_bar_snapshot(struct pci_dev *, unsigned);
bool drm_probe_bar0(struct pci_dev *, uint32_t, uint32_t *);
#define drm_graphics_start(dev, bar) (drm_bar_snapshot((dev), (bar)).base)
#define drm_graphics_len(dev, bar) (drm_bar_snapshot((dev), (bar)).bytes)
#else
#define drm_graphics_start pci_resource_start
#define drm_graphics_len pci_resource_len
#endif
#endif
