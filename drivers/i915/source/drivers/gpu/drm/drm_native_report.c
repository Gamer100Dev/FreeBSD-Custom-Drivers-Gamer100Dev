/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/malloc.h>
#include <sys/sbuf.h>
#include <sys/unistd.h>
#include <linux/seq_file.h>
#include <drm/drm_native_scalar.h>
#undef file

static MALLOC_DEFINE(M_DRMREPORT, "drmreport", "Graphics debug snapshots");

/* lindebugfs constructs a private linux_file for each uio. A readv
 * can call us many times. Render once, lazily, never on a write-only open.
 * Keep seq first for existing attribute writers that access m->private. */
struct drm_report {
	struct seq_file seq;
	struct sbuf text;
	int (*show)(struct seq_file *, void *);
	off_t cursor;
	int status;
	bool ready;
	char local[512];
};

static ssize_t
report_slice(const char *data, size_t size, char *out, size_t n, off_t *pos)
{
	if (*pos < 0)
		return -EINVAL;
	if ((uint64_t)*pos >= size || n == 0)
		return 0;
	n = MIN(n, size - (size_t)*pos);
	if (copyout(data + *pos, out, n))
		return -EFAULT;
	*pos += n;
	return n;
}

int
drm_report_append(struct seq_file *m, const void *data, size_t n)
{
	if (n && sbuf_bcat(m->buf, data, n))
		return -1;
	m->size = sbuf_len(m->buf);
	return 0;
}

void
drm_report_vprintf(struct seq_file *m, const char *fmt, va_list args)
{
	if (sbuf_vprintf(m->buf, fmt, args) == 0)
		m->size = sbuf_len(m->buf);
}

void
drm_report_printf(struct seq_file *m, const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	drm_report_vprintf(m, fmt, args);
	va_end(args);
}

int
drm_report_open(struct linux_file *lf, int (*show)(struct seq_file *, void *),
    void *data, size_t hint)
{
	struct drm_report *r;

	if (!show || hint > INT_MAX)
		return -EINVAL;
	r = malloc(sizeof(*r), M_DRMREPORT, M_ZERO | M_NOWAIT);
	if (!r)
		return -ENOMEM;
	r->show = show;
	r->seq.file = lf;
	r->seq.private = data;
	r->seq.buf = sbuf_new(&r->text, hint > sizeof(r->local) ? NULL : r->local,
	    MAX(hint, sizeof(r->local)), SBUF_AUTOEXTEND | SBUF_NOWAIT);
	if (!r->seq.buf) {
		free(r, M_DRMREPORT);
		return -ENOMEM;
	}
	lf->private_data = r;
	return 0;
}

static int
report_render(struct drm_report *r)
{
	if (!r->ready) {
		r->status = r->show(&r->seq, NULL);
		if (!r->status)
			r->status = -sbuf_finish(&r->text);
		r->ready = true;
	}
	return r->status;
}

ssize_t
drm_report_read(struct linux_file *lf, char *dst, size_t count, off_t *pos)
{
	struct drm_report *r = lf->private_data;
	ssize_t ret;

	if (*pos < 0 || !count)
		return *pos < 0 ? -EINVAL : 0;
	if (report_render(r))
		return r->status;
	ret = report_slice(sbuf_data(&r->text), sbuf_len(&r->text), dst, count, pos);
	if (ret >= 0)
		r->cursor = *pos;
	return ret;
}

off_t
drm_report_seek(struct linux_file *lf, off_t offset, int whence)
{
	struct drm_report *r = lf->private_data;
	off_t base, result;

	switch (whence) {
	case SEEK_SET: base = 0; break;
	case SEEK_CUR: base = r->cursor; break;
	case SEEK_END:
		if (report_render(r))
			return r->status;
		base = sbuf_len(&r->text);
		break;
	default: return -EINVAL;
	}
	if (__builtin_add_overflow(base, offset, &result) || result < 0)
		return -EINVAL;
	r->cursor = result;
	return result;
}

int
drm_report_close(struct vnode *vn, struct linux_file *lf)
{
	struct drm_report *r = lf->private_data;

	lf->private_data = NULL;
	sbuf_delete(&r->text);
	free(r, M_DRMREPORT);
	return 0;
}

/* Per-uio numeric controls. The underlying device's locking is unchanged. */
struct drm_scalar {
	int (*get)(void *, uint64_t *);
	int (*set)(void *, uint64_t);
	void *data;
	const char *format;
	size_t len;
	char text[48];
};

int
drm_scalar_open(struct vnode *vn, struct linux_file *lf,
    int (*get)(void *, uint64_t *), int (*set)(void *, uint64_t), const char *fmt)
{
	struct drm_scalar *s;
	int ret = nonseekable_open(vn, lf);

	if (ret)
		return ret;
	s = malloc(sizeof(*s), M_DRMREPORT, M_NOWAIT | M_ZERO);
	if (!s)
		return -ENOMEM;
	s->data = vn->v_data;
	s->format = fmt;
	s->get = get;
	s->set = set;
	lf->private_data = s;
	return 0;
}

ssize_t
drm_scalar_read(struct linux_file *lf, char *dst, size_t count, off_t *pos)
{
	struct drm_scalar *s = lf->private_data;
	uint64_t val;
	int ret;

	if (!s->get)
		return -EFAULT;
	if (*pos < 0 || !count)
		return *pos < 0 ? -EINVAL : 0;
	if (!s->len) {
		ret = s->get(s->data, &val);
		if (ret)
			return ret;
		ret = snprintf(s->text, sizeof(s->text), s->format, (unsigned long long)val);
		if (ret < 0 || (size_t)ret >= sizeof(s->text))
			return -EOVERFLOW;
		s->len = ret + 1; /* preserve FreeBSD attribute terminator */
	}
	return report_slice(s->text, s->len, dst, count, pos);
}

ssize_t
drm_scalar_write(struct linux_file *lf, const char *src, size_t count, off_t *pos)
{
	struct drm_scalar *s = lf->private_data;
	char small[48], *buf;
	unsigned long long val;
	int ret;

	if (!s->set)
		return -EFAULT;
	if (*pos || !count || count > IOSIZE_MAX)
		return -EINVAL;
	buf = count < sizeof(small) ? small :
	    malloc(count + 1, M_DRMREPORT, M_NOWAIT);
	if (!buf)
		return -ENOMEM;
	ret = -copyin(src, buf, count);
	if (!ret) {
		buf[count] = 0;
		ret = kstrtoull(buf, 0, &val);
	}
	if (buf != small)
		free(buf, M_DRMREPORT);
	if (!ret)
		ret = s->set(s->data, val);
	if (ret)
		return ret;
	s->len = 0;
	return count;
}

int
drm_scalar_close(struct vnode *vn, struct linux_file *lf)
{
	free(lf->private_data, M_DRMREPORT);
	lf->private_data = NULL;
	return 0;
}
