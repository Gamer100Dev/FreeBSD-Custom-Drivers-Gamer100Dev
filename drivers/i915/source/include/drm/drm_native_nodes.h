/* SPDX-License-Identifier: MIT */
#ifndef DRM_NATIVE_NODES_H
#define DRM_NATIVE_NODES_H
struct file_operations;
int drm_nodes_create(const struct file_operations *, uid_t, gid_t, int);
void drm_nodes_destroy(void);
#endif
