/* SPDX-License-Identifier: MIT */
#ifndef DRM_MAPPING_FILE_H
#define DRM_MAPPING_FILE_H
struct linux_file;
struct file_operations;
struct linux_file *drm_mapping_file(const struct file_operations *, void *);
void drm_mapping_drop(struct linux_file *);
void drm_mapping_discard(struct linux_file *);
struct wait_queue_head;
struct poll_table_struct;
void drm_event_watch(struct linux_file *, struct wait_queue_head *, struct poll_table_struct *);
#endif
