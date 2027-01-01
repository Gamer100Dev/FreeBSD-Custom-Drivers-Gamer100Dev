/* SPDX-License-Identifier: MIT */
#ifndef DRM_FREEBSD_CALL_H
#define DRM_FREEBSD_CALL_H
#include <sys/types.h>
struct work_struct;
struct drm_call {
	struct work_struct *job;
	void *data;
	unsigned length;
	int interrupt;
	bool active;
};
struct drm_call *drm_call_state(bool);
void drm_call_interrupted(int);
#endif
