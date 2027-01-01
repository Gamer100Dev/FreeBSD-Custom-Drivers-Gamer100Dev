/* SPDX-License-Identifier: MIT */
#ifndef DRM_NATIVE_SCALAR_H
#define DRM_NATIVE_SCALAR_H
#include <linux/fs.h>
int drm_scalar_open(struct vnode *, struct linux_file *,
    int (*)(void *, uint64_t *), int (*)(void *, uint64_t), const char *);
ssize_t drm_scalar_read(struct linux_file *, char *, size_t, off_t *);
ssize_t drm_scalar_write(struct linux_file *, const char *, size_t, off_t *);
int drm_scalar_close(struct vnode *, struct linux_file *);
#define DRM_SCALAR_ATTRIBUTE(name,get,set,fmt) \
static int name##_open(struct vnode *vn, struct linux_file *lf) \
{ return drm_scalar_open(vn, lf, get, set, fmt); } \
static const struct file_operations name = { \
	.owner = THIS_MODULE, .open = name##_open, .release = drm_scalar_close, \
	.read = drm_scalar_read, .write = drm_scalar_write, .llseek = no_llseek \
}
#endif
