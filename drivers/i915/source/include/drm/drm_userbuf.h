/* SPDX-License-Identifier: MIT */
#ifndef DRM_USERBUF_H
#define DRM_USERBUF_H
#include <drm/drm_heap.h>
#include <linux/err.h>
#include <linux/uaccess.h>
static inline void *
drm_userbuf(const void *src, size_t n, bool terminate)
{
	char *dst;
	int error;

	if (n > SIZE_MAX - PAGE_SIZE)
		return ERR_PTR(-EOVERFLOW);
	dst = malloc(MAX(n + terminate, sizeof(void *)), M_DRMHEAP, M_WAITOK);
	error = n ? drm_user_read(src, dst, n) : 0;
	if (error) {
		free(dst, M_DRMHEAP);
		return ERR_PTR(error);
	}
	if (terminate)
		dst[n] = 0;
	return dst;
}
#endif
