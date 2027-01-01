/* SPDX-License-Identifier: MIT */
#ifndef DRM_SUBJECT_H
#define DRM_SUBJECT_H
#include <sys/types.h>
void drm_fault_stack(void);
void drm_fault_warn(const char *, const char *, int);
pid_t drm_subject(pid_t, char *, size_t, uid_t *);
#endif
