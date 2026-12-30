/* SPDX-License-Identifier: MIT */
/*
 * Copyright © 2020 Intel Corporation
 */

#ifndef SHMEM_UTILS_H
#define SHMEM_UTILS_H

#include <linux/types.h>

#ifdef __FreeBSD__
struct vm_object;
struct vm_page;
unsigned int i915_shmem_grab(struct vm_object *, vm_pindex_t,
			     struct vm_page **, unsigned int);
#endif
struct iosys_map;
struct drm_i915_gem_object;
struct file;
#ifdef __FreeBSD__
typedef struct vm_object *i915_image_t;
#else
typedef struct file *i915_image_t;
#endif

i915_image_t shmem_create_from_data(const char *name, void *data, size_t len);
i915_image_t shmem_create_from_object(struct drm_i915_gem_object *obj);

#ifdef __linux__
void *shmem_pin_map(i915_image_t file);
void shmem_unpin_map(i915_image_t file, void *ptr);
#endif

int shmem_read_to_iosys_map(i915_image_t file, loff_t off,
			    struct iosys_map *map, size_t map_off, size_t len);
int shmem_read(i915_image_t file, loff_t off, void *dst, size_t len);
int shmem_write(i915_image_t file, loff_t off, void *src, size_t len);

#endif /* SHMEM_UTILS_H */
