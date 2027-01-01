/* SPDX-License-Identifier: MIT */
#ifndef DRM_FREEBSD_UACCESS_H
#define DRM_FREEBSD_UACCESS_H
#include_next <linux/uaccess.h>
#ifdef DRM_NATIVE_FREEBSD
#include <sys/ioccom.h>
#include <sys/systm.h>

/* FreeBSD fileops encodes offsets for non-direct ioctl dispatch. Only
 * those addresses require the per-thread descriptor in drm_ioctl.c. */
#define DRM_IOCTL_WINDOW_BASE 0x10000UL
int drm_ioctl_window_copy(size_t, void *, size_t, int);
static inline int
drm_user_read(const void *src, void *dst, size_t len)
{
	uintptr_t off = (uintptr_t)src - DRM_IOCTL_WINDOW_BASE;

	if (__predict_false(off < IOCPARM_MAX))
		return drm_ioctl_window_copy(off, dst, len, 0);
	return -copyin(src, dst, len);
}

static inline int
drm_user_write(const void *src, void *dst, size_t len)
{
	uintptr_t off = (uintptr_t)dst - DRM_IOCTL_WINDOW_BASE;

	if (__predict_false(off < IOCPARM_MAX))
		return drm_ioctl_window_copy(off, __DECONST(void *, src), len, 1);
	return -copyout(src, dst, len);
}

/* Also covers get_user and memdup_user in the shared headers. */
#define linux_copyin(src,dst,len) drm_user_read((src),(dst),(len))
#define linux_copyout(src,dst,len) drm_user_write((src),(dst),(len))
#endif
#endif
