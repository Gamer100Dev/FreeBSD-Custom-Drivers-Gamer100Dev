/* SPDX-License-Identifier: MIT */
#ifndef DRM_NATIVE_OWNER_H
#define DRM_NATIVE_OWNER_H
struct device;
struct drm_driver;
struct drm_device;
/* Sized allocation with DRM embedded first. Caller drops the initial
 * reference on failed probe or after unregistering the device. */
struct drm_device *drm_owner_alloc(const struct drm_driver *, struct device *, size_t);
#endif
