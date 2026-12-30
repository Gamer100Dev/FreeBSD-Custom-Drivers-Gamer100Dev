// SPDX-License-Identifier: GPL-2.0-only
/*
 * drivers/dma-buf/sync_file.c
 *
 * Copyright (C) 2012 Google, Inc.
 */

/* Native FreeBSD sync descriptors. The FreeBSD ioctl layer supplies the
 * outer structure in kernel memory. Only the nested fence array is a
 * userspace pointer. The file owns the fence until the last fdrop.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/capsicum.h>
#include <sys/fcntl.h>
#include <sys/file.h>
#include <sys/filedesc.h>
#include <sys/filio.h>
#include <sys/event.h>
#include <sys/poll.h>
#include <sys/selinfo.h>
#include <sys/stat.h>
#include <sys/user.h>
#include <linux/dma-fence-unwrap.h>
#include <linux/sync_file.h>
#include <uapi/linux/sync_file.h>
#undef file
#undef fget

MALLOC_DECLARE(M_DMABUF);

struct sync_file {
	struct dma_fence *fence;
	struct dma_fence_cb cb;
	struct selinfo sel;
	struct mtx lock;
	volatile u_int armed;
	char user_name[32];
};

static fo_close_t sync_close;
static fo_ioctl_t sync_ioctl;
static fo_poll_t sync_poll;
static fo_kqfilter_t sync_kqfilter;
static fo_stat_t sync_stat;
static fo_fill_kinfo_t sync_kinfo;

static const struct fileops sync_ops = {
	.fo_read = invfo_rdwr,
	.fo_write = invfo_rdwr,
	.fo_truncate = invfo_truncate,
	.fo_close = sync_close,
	.fo_ioctl = sync_ioctl,
	.fo_poll = sync_poll,
	.fo_kqfilter = sync_kqfilter,
	.fo_stat = sync_stat,
	.fo_fill_kinfo = sync_kinfo,
	.fo_chmod = invfo_chmod,
	.fo_chown = invfo_chown,
	.fo_sendfile = invfo_sendfile,
	.fo_cmp = file_kcmp_generic,
	.fo_flags = DFLAG_PASSABLE,
};

struct sync_file *
sync_file_create(struct dma_fence *fence)
{
	struct sync_file *sf;

	sf = malloc(sizeof(*sf), M_DMABUF, M_WAITOK | M_ZERO);
	sf->fence = dma_fence_get(fence);
	mtx_init(&sf->lock, "sync_file", NULL, MTX_DEF);
	knlist_init_mtx(&sf->sel.si_note, &sf->lock);
	return (sf);
}

static void
sync_file_drop(struct sync_file *sf)
{
	/* remove_callback takes the fence lock, waiting for any notification
	 * using this storage. Do not hold the knlist lock across removal. */
	if (sf->armed)
		dma_fence_remove_callback(sf->fence, &sf->cb);
	seldrain(&sf->sel);
	knlist_clear(&sf->sel.si_note, 0);
	knlist_destroy(&sf->sel.si_note);
	mtx_destroy(&sf->lock);
	dma_fence_put(sf->fence);
	free(sf, M_DMABUF);
}

static int
sync_close(struct file *fp, struct thread *td)
{
	sync_file_drop(fp->f_data);
	return (0);
}

/* Retain the reserved file itself. A concurrent close/dup2 of the fd
 * must never replace our target or cause rollback to close another file. */
int
sync_file_reserve(struct sync_file_slot *slot)
{
	struct file *fp;
	int error, fd;

	error = falloc(curthread, &fp, &fd, O_CLOEXEC);
	if (error)
		return (-error);
	slot->fp = fp;
	return (fd);
}

void
sync_file_cancel(struct sync_file_slot *slot, int fd, struct sync_file *sf)
{
	if (sf)
		sync_file_drop(sf);
	if (slot->fp) {
		fdclose(curthread, slot->fp, fd);
		fdrop((struct file *)slot->fp, curthread);
		slot->fp = NULL;
	}
}

void
sync_file_publish(struct sync_file_slot *slot, struct sync_file *sf)
{
	struct file *fp = slot->fp;

	finit(fp, FREAD, DTYPE_DEV, sf, &sync_ops);
	fdrop(fp, curthread);
	slot->fp = NULL;
}

int
sync_file_export(struct dma_fence *fence)
{
	struct sync_file_slot slot = {};
	int fd = sync_file_reserve(&slot);

	if (fd >= 0)
		sync_file_publish(&slot, sync_file_create(fence));
	return (fd);
}

static struct file *
sync_fdget(int fd)
{
	struct file *fp;
	cap_rights_t rights;

	if (fget(curthread, fd, cap_rights_init(&rights, CAP_READ), &fp))
		return (NULL);
	if (fp->f_ops != &sync_ops) {
		fdrop(fp, curthread);
		return (NULL);
	}
	return (fp);
}

struct dma_fence *
sync_file_get_fence(int fd)
{
	struct file *fp = sync_fdget(fd);
	struct dma_fence *fence;

	if (fp == NULL)
		return (NULL);
	fence = dma_fence_get(((struct sync_file *)fp->f_data)->fence);
	fdrop(fp, curthread);
	return (fence);
}

static void
sync_notify(struct sync_file *sf)
{
	selwakeup(&sf->sel);
	KNOTE_UNLOCKED(&sf->sel.si_note, 0);
}

static void
sync_callback(struct dma_fence *fence, struct dma_fence_cb *cb)
{
	sync_notify(container_of(cb, struct sync_file, cb));
}

static void
sync_arm(struct sync_file *sf)
{
	if (atomic_cmpset_int(&sf->armed, 0, 1) &&
	    dma_fence_add_callback(sf->fence, &sf->cb, sync_callback))
		sync_notify(sf);
}

static int
sync_poll(struct file *fp, int events, struct ucred *cred, struct thread *td)
{
	struct sync_file *sf = fp->f_data;

	events &= POLLIN | POLLRDNORM;
	if (events && !dma_fence_is_signaled(sf->fence)) {
		selrecord(td, &sf->sel);
		sync_arm(sf);
		if (!dma_fence_is_signaled(sf->fence))
			return (0);
	}
	return (events);
}

static void
sync_detach(struct knote *kn)
{
	struct sync_file *sf = kn->kn_hook;

	knlist_remove(&sf->sel.si_note, kn, 0);
}

static int
sync_event(struct knote *kn, long hint)
{
	struct sync_file *sf = kn->kn_hook;

	/* Called with knlist locked, including from the fence callback.
	 * Testing the published bit never recursively takes the fence lock. */
	return (kn->kn_filter == EVFILT_READ &&
	    test_bit(DMA_FENCE_FLAG_SIGNALED_BIT, &sf->fence->flags));
}

static const struct filterops sync_filter = {
	.f_isfd = 1,
	.f_detach = sync_detach,
	.f_event = sync_event,
};

static int
sync_kqfilter(struct file *fp, struct knote *kn)
{
	struct sync_file *sf = fp->f_data;

	if (kn->kn_filter != EVFILT_READ && kn->kn_filter != EVFILT_WRITE)
		return (EINVAL);
	kn->kn_fop = &sync_filter;
	kn->kn_hook = sf;
	sync_arm(sf);
	knlist_add(&sf->sel.si_note, kn, 0);
	return (0);
}

static int
sync_stat(struct file *fp, struct stat *st, struct ucred *cred)
{
	bzero(st, sizeof(*st));
	st->st_mode = S_IFIFO | S_IRUSR;
	return (0);
}

static int
sync_kinfo(struct file *fp, struct kinfo_file *kif, struct filedesc *fdp)
{
	kif->kf_type = KF_TYPE_DEV;
	strlcpy(kif->kf_path, "sync_file", sizeof(kif->kf_path));
	return (0);
}

/**
 * sync_file_get_name - get the name of the sync_file
 * @sync_file:		sync_file to get the fence from
 * @buf:		destination buffer to copy sync_file name into
 * @len:		available size of destination buffer.
 *
 * Each sync_file may have a name assigned either by the user (when merging
 * sync_files together) or created from the fence it contains. In the latter
 * case construction of the name is deferred until use, and so requires
 * sync_file_get_name().
 *
 * Returns: a string representing the name.
 */
char *sync_file_get_name(struct sync_file *sync_file, char *buf, int len)
{
	if (sync_file->user_name[0]) {
		strscpy(buf, sync_file->user_name, len);
	} else {
		struct dma_fence *fence = sync_file->fence;

		snprintf(buf, len, "%s-%s%llu-%llu",
			 fence->ops->get_driver_name(fence),
			 fence->ops->get_timeline_name(fence),
			 (unsigned long long)fence->context,
			 (unsigned long long)fence->seqno);
	}

	return buf;
}

static int sync_fill_fence_info(struct dma_fence *fence,
				 struct sync_fence_info *info)
{
	strscpy(info->obj_name, fence->ops->get_timeline_name(fence),
		sizeof(info->obj_name));
	strscpy(info->driver_name, fence->ops->get_driver_name(fence),
		sizeof(info->driver_name));

	info->status = dma_fence_get_status(fence);
	info->timestamp_ns =
		dma_fence_is_signaled(fence) ?
			ktime_to_ns(dma_fence_timestamp(fence)) :
			ktime_set(0, 0);

	return info->status;
}

static int
sync_merge(struct sync_file *a, struct sync_merge_data *data)
{
	struct sync_file_slot slot = {};
	struct dma_fence *f;
	struct sync_file *result;
	struct file *fp;
	int fd;

	if (data->flags || data->pad)
		return (EINVAL);
	fp = sync_fdget(data->fd2);
	if (!fp)
		return (ENOENT);
	f = dma_fence_unwrap_merge(a->fence,
	    ((struct sync_file *)fp->f_data)->fence);
	fdrop(fp, curthread);
	if (!f)
		return (ENOMEM);
	fd = sync_file_reserve(&slot);
	if (fd < 0) {
		dma_fence_put(f);
		return (-fd);
	}
	result = sync_file_create(f);
	dma_fence_put(f);
	data->name[sizeof(data->name) - 1] = '\0';
	strlcpy(result->user_name, data->name, sizeof(result->user_name));
	data->fence = fd;
	sync_file_publish(&slot, result);
	return (0);
}

static int
sync_info(struct sync_file *sf, struct sync_file_info *info)
{
	struct sync_fence_info *details;
	struct dma_fence_unwrap iter;
	struct dma_fence *fence;
	size_t n = 0, cap;
	int error;

	if (info->flags || info->pad)
		return (EINVAL);
	dma_fence_unwrap_for_each(fence, &iter, sf->fence)
		n++;
	if (n > UINT32_MAX || n > SIZE_MAX / sizeof(*details))
		return (EOVERFLOW);
	if (info->num_fences == 0 || !n)
		info->status = dma_fence_get_status(sf->fence);
	else {
		if (info->num_fences < n)
			return (EINVAL);
		cap = n;
		details = mallocarray(n, sizeof(*details), M_DMABUF,
		    M_WAITOK | M_ZERO);
		info->status = 1;
		n = 0;
		dma_fence_unwrap_for_each(fence, &iter, sf->fence) {
			int status;

			if (n == cap) {
				dma_fence_put(iter.chain);
				free(details, M_DMABUF);
				return (EAGAIN);
			}
			status = sync_fill_fence_info(fence, &details[n++]);
			if (info->status > 0)
				info->status = status;
		}
		error = copyout(details, (void *)(uintptr_t)info->sync_fence_info,
		    n * sizeof(*details));
		free(details, M_DMABUF);
		if (error)
			return (error);
	}
	info->num_fences = n;
	sync_file_get_name(sf, info->name, sizeof(info->name));
	return (0);
}

static int
sync_ioctl(struct file *fp, u_long cmd, void *data, struct ucred *cred,
    struct thread *td)
{
	struct sync_file *sf = fp->f_data;
	struct sync_set_deadline *ts;

	switch (cmd) {
	case SYNC_IOC_MERGE:
		return (sync_merge(sf, data));
	case SYNC_IOC_FILE_INFO:
		return (sync_info(sf, data));
	case SYNC_IOC_SET_DEADLINE:
		ts = data;
		if (ts->pad)
			return (EINVAL);
		dma_fence_set_deadline(sf->fence, ns_to_ktime(ts->deadline_ns));
		return (0);
	default:
		return (ENOTTY);
	}
}
