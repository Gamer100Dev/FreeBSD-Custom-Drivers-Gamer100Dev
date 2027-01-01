/* SPDX-License-Identifier: MIT */
#ifndef DRM_BSD_KERNEL_H
#define DRM_BSD_KERNEL_H
#include_next <linux/kernel.h>
#ifdef DRM_USE_JOBS
void drm_fault_stack(void);
void drm_fault_warn(const char *, const char *, int);
#undef dump_stack
#define dump_stack() drm_fault_stack()
#undef WARN_ON
#define WARN_ON(condition) ({ \
	bool _drm_warn = !!(condition); \
	if (__predict_false(_drm_warn)) \
		drm_fault_warn(#condition, __FILE__, __LINE__); \
	_drm_warn; \
})
#undef WARN_ON_ONCE
#define WARN_ON_ONCE(condition) ({ \
	static volatile u_int _drm_once; \
	bool _drm_warn = !!(condition); \
	if (__predict_false(_drm_warn) && atomic_cmpset_int(&_drm_once, 0, 1)) \
		drm_fault_warn(#condition, __FILE__, __LINE__); \
	_drm_warn; \
})
#endif
#endif
