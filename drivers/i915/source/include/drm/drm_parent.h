/* SPDX-License-Identifier: MIT */
#ifndef DRM_PARENT_H
#define DRM_PARENT_H
struct device;
int drm_parent_rollback(struct device *, void (*)(void *), void *);
#endif
