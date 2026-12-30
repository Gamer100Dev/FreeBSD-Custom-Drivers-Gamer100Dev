/* SPDX-License-Identifier: MIT */
#ifndef TTM_DEBUG_H
#define TTM_DEBUG_H

#ifdef DRM_NATIVE_FREEBSD
#include <sys/sbuf.h>
#include <sys/unistd.h>
#include <linux/seq_file.h>
#include "ttm_module.h"

/*
 * lindebugfs opens a temporary file for one uio and may issue one read
 * for each iovec. Keep the report stable across that uio. In particular
 * a fragmented read of a shrink control must not run the shrinker twice.
 */
struct ttm_snapshot {
	struct sbuf text;
	off_t cursor;
	char storage[1024];
};

static inline int
ttm_snapshot_open(struct vnode *vn, struct linux_file *lf,
    int (*render)(struct seq_file *, void *))
{
	struct ttm_snapshot *snap;
	struct seq_file out = { .private = vn->v_data };
	int error;

	snap = malloc(sizeof(*snap), M_TTM, M_NOWAIT);
	if (snap == NULL)
		return -ENOMEM;
	snap->cursor = 0;
	out.buf = sbuf_new(&snap->text, snap->storage, sizeof(snap->storage),
	    SBUF_AUTOEXTEND | SBUF_NOWAIT);
	error = render(&out, NULL);
	if (!error)
		error = -sbuf_finish(out.buf);
	if (error) {
		sbuf_delete(out.buf);
		free(snap, M_TTM);
		return error;
	}
	lf->private_data = snap;
	return 0;
}

static ssize_t
ttm_snapshot_read(struct linux_file *lf, char *dst, size_t count, off_t *pos)
{
	struct ttm_snapshot *snap = lf->private_data;
	ssize_t length = sbuf_len(&snap->text);
	int error;

	if (*pos < 0)
		return -EINVAL;
	if (*pos >= length || !count)
		return 0;
	count = MIN(count, (size_t)(length - *pos));
	error = copyout(sbuf_data(&snap->text) + *pos, dst, count);
	if (error)
		return -error;
	*pos += count;
	snap->cursor = *pos;
	return count;
}

static off_t
ttm_snapshot_seek(struct linux_file *lf, off_t delta, int whence)
{
	struct ttm_snapshot *snap = lf->private_data;
	off_t base, pos;

	switch (whence) {
	case SEEK_SET: base = 0; break;
	case SEEK_CUR: base = snap->cursor; break;
	case SEEK_END: base = sbuf_len(&snap->text); break;
	default: return -EINVAL;
	}
	if (__builtin_add_overflow(base, delta, &pos) || pos < 0)
		return -EINVAL;
	snap->cursor = pos;
	return pos;
}

static int
ttm_snapshot_release(struct vnode *vn, struct linux_file *lf)
{
	struct ttm_snapshot *snap = lf->private_data;

	sbuf_delete(&snap->text);
	free(snap, M_TTM);
	lf->private_data = NULL;
	return 0;
}

#define TTM_REPORT(name)						\
static int name##_open(struct vnode *vn, struct linux_file *lf)		\
{									\
	return ttm_snapshot_open(vn, lf, name##_show);			\
}									\
static const struct file_operations name##_fops = {			\
	.owner = THIS_MODULE, .open = name##_open,			\
	.read = ttm_snapshot_read, .llseek = ttm_snapshot_seek,		\
	.release = ttm_snapshot_release,					\
}

#define ttm_report(m, ...) sbuf_printf((m)->buf, __VA_ARGS__)
#else
#define TTM_REPORT(name) DEFINE_SHOW_ATTRIBUTE(name)
#define ttm_report(m, ...) seq_printf(m, __VA_ARGS__)
#endif
#endif
