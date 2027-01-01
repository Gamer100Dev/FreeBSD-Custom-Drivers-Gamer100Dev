/* SPDX-License-Identifier: MIT */
/* Native DRM devfs endpoint. devfs supplies per-open storage, file status,
 * descriptor passing, capability and mapping checks. No process-global fd
 * table or persistent reference to a Linux character device. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/conf.h>
#include <drm/drm_call.h>
#include <sys/file.h>
#include <sys/filio.h>
#include <sys/event.h>
#include <sys/proc.h>
#include <sys/sched.h>
#include <sys/sysent.h>
#include <sys/syscall.h>
#include <sys/queue.h>
#include <sys/tree.h>
#include <sys/sx.h>
#include <sys/rwlock.h>
#include <sys/poll.h>
#include <sys/vnode.h>
#include <vm/vm.h>
#include <vm/vm_object.h>
#include <vm/vm_page.h>
#include <vm/vm_pager.h>
#include <sys/sglist.h>
#include <drm/drm_file.h>
#include <drm/drm_mapping_file.h>
#include <drm/drm_native_nodes.h>
#include <linux/mm.h>
#include <linux/poll.h>
#include <linux/uaccess.h>
#undef file
#undef cdev
#undef current
#undef RB_ROOT
#define RB_ROOT(h) ((h)->rbh_root)
bool drm_devfs_busy(void);
#undef free
#undef malloc

static MALLOC_DEFINE(M_DRMOPEN, "drmopen", "DRM devfs files and mappings");
static volatile u_int clients;

bool
drm_devfs_busy(void)
{
	return atomic_load_acq_int(&clients) != 0;
}

/* The ioctl ABI distinguishes a signal from a restart. Keep that
 * distinction until all interruptible waits have native return codes. */
static int
drm_status(int error)
{
	struct drm_call *t = drm_call_state(false);
	if (error == EINTR || error == ERESTARTSYS || error == ERESTART) {
		int saved = t && t->active ? t->interrupt : 0;
		if (t)
			t->interrupt = 0;
		return saved == ERESTART ? ERESTART : EINTR;
	}
	return error;
}

static struct linux_file *
drm_client_file(void)
{
	void *data;
	if (devfs_get_cdevpriv(&data))
		return NULL;
	return data;
}

static void
drm_free_client(struct rcu_head *rcu)
{
	struct linux_file *f = container_of(rcu, struct linux_file, rcu);
	free(f, M_DRMOPEN);
	atomic_subtract_rel_int(&clients, 1);
}

static void
drm_close_client(void *data)
{
	struct linux_file *f = data;
	struct linux_file_wait_queue *w = &f->f_wait_queue;

	if (w->wqh != NULL) {
		mtx_lock(&w->wqh->lock);
		list_del_init(&w->wq.entry);
		mtx_unlock(&w->wqh->lock);
	}
	seldrain(&f->f_selinfo);
	funsetown(&f->f_sigio);
	if (f->f_op->release)
		f->f_op->release(f->f_vnode, f);
	knlist_destroy(&f->f_selinfo.si_note);
	mtx_destroy(&f->f_kqlock);
	vrele(f->f_vnode);
	call_rcu(&f->rcu, drm_free_client);
}

static int
drm_fdopen(struct cdev *dev, int flags, struct thread *td, struct file *fp)
{
	const struct file_operations *ops = dev->si_drv1;
	struct linux_file *f;
	int error;

	if (!ops || !ops->open)
		return ENXIO;
	atomic_add_int(&clients, 1);
	f = malloc(sizeof(*f), M_DRMOPEN, M_WAITOK | M_ZERO);
	f->_file = fp;
	f->f_vnode = fp->f_vnode;
	f->f_dentry = &f->f_dentry_store;
	f->f_mode = f->f_flags = fp->f_flag;
	f->f_count = 1;
	f->f_op = ops;
	mtx_init(&f->f_kqlock, "drm knotes", NULL, MTX_DEF);
	knlist_init_mtx(&f->f_selinfo.si_note, &f->f_kqlock);
	error = -ops->open(f->f_vnode, f);
	if (error) {
		knlist_destroy(&f->f_selinfo.si_note);
		mtx_destroy(&f->f_kqlock);
		free(f, M_DRMOPEN);
		atomic_subtract_rel_int(&clients, 1);
		return drm_status(error);
	}
	vref(f->f_vnode);
	error = devfs_set_cdevpriv(f, drm_close_client);
	if (error)
		drm_close_client(f);
	return error;
}

static int
drm_dev_ioctl(struct cdev *dev, u_long cmd, caddr_t data, int flags,
    struct thread *td)
{
	struct linux_file *f = drm_client_file();
	unsigned len = IOCPARM_LEN(cmd);
	int error = ENOTTY;
	struct drm_call *t, previous;
	u_long arg;

	if (!f)
		return EBADF;
	f->f_flags = f->_file->f_flag;
	if (cmd == FIONBIO)
		return 0;
	if (cmd == FIOASYNC)
		return f->f_op->fasync ? -f->f_op->fasync(0, f,
		    f->f_flags & FASYNC) : 0;
	if (cmd == FIOGETOWN) {
		*(int *)data = fgetown(&f->f_sigio);
		return 0;
	}
	if (cmd == FIOSETOWN)
		return fsetown(*(int *)data, &f->f_sigio);
	if (len > IOCPARM_MAX)
		return EINVAL;
	t = drm_call_state(true);
	if (!t)
		return ENOMEM;
	previous = *t;
	*t = (struct drm_call){ .data = len ? data : NULL, .length = len, .job = previous.job, .active = true };
	arg = len ? DRM_IOCTL_WINDOW_BASE : (u_long)*(void **)data;
#ifdef COMPAT_FREEBSD32
	if (SV_PROC_FLAG(td->td_proc, SV_ILP32) && f->f_op->compat_ioctl)
		error = -f->f_op->compat_ioctl(f, cmd, arg);
#endif
	if (error == ENOTTY && f->f_op->unlocked_ioctl)
		error = -f->f_op->unlocked_ioctl(f, cmd, arg);
	error = drm_status(error);
	*t = previous;
	/* kern_ioctl copies out only on success. Preserve partial output
	 * on native error returns, e.g. counts returned with ENOSPC. */
	if (error && len && (cmd & IOC_OUT) && !(td->td_pflags & TDP_KTHREAD) &&
	    SV_PROC_ABI(td->td_proc) == SV_ABI_FREEBSD &&
	    td->td_sa.code == SYS_ioctl &&
	    copyout(data, (void *)(uintptr_t)td->td_sa.args[2], len))
		error = EFAULT;
	return error;
}

static int
drm_dev_read(struct cdev *dev, struct uio *u, int flags)
{
	struct linux_file *f = drm_client_file();
	struct drm_call *t, previous;
	ssize_t n;

	if (!f || !f->f_op->read)
		return ENXIO;
	if (u->uio_iovcnt != 1 || u->uio_segflg != UIO_USERSPACE)
		return EOPNOTSUPP;
	f->f_flags = f->_file->f_flag;
	t = drm_call_state(true);
	if (!t)
		return ENOMEM;
	previous = *t;
	*t = (struct drm_call){ .job = previous.job, .active = true };
	n = f->f_op->read(f, u->uio_iov->iov_base, u->uio_resid,
	    &u->uio_offset);
	if (n < 0)
		n = -drm_status(-n);
	*t = previous;
	if (n < 0)
		return -n;
	u->uio_resid -= n;
	u->uio_iov->iov_len -= n;
	u->uio_iov->iov_base = (char *)u->uio_iov->iov_base + n;
	return 0;
}

static int
drm_dev_poll(struct cdev *dev, int events, struct thread *td)
{
	struct linux_file *f = drm_client_file();
	if (!f || !f->f_op->poll)
		return POLLERR;
	return f->f_op->poll(f, (void *)1) & (events | POLLERR | POLLHUP);
}

static void
drm_kn_detach(struct knote *kn)
{
	struct linux_file *f = kn->kn_hook;
	knlist_remove(&f->f_selinfo.si_note, kn, 0);
}

static int
drm_kn_event(struct knote *kn, long hint)
{
	struct linux_file *f = kn->kn_hook;
	struct drm_file *priv = f->private_data;
	/* Called with knlist locked. Never take the event producer lock
	 * here. Rearm before sampling so a racing producer notifies us. */
	atomic_store_rel_int(&f->f_wait_queue.state.counter, LINUX_FWQ_STATE_QUEUED);
	atomic_thread_fence_seq_cst();
	return kn->kn_filter == EVFILT_READ && !list_empty(&priv->event_list);
}

static const struct filterops drm_kn_ops = {
	.f_isfd = 1, .f_detach = drm_kn_detach, .f_event = drm_kn_event
};

static int
drm_dev_filter(struct cdev *dev, struct knote *kn)
{
	struct linux_file *f = drm_client_file();
	if (!f || !f->f_op->poll)
		return ENXIO;
	if (kn->kn_filter != EVFILT_READ && kn->kn_filter != EVFILT_WRITE)
		return EINVAL;
	(void)f->f_op->poll(f, NULL);
	kn->kn_hook = f;
	kn->kn_fop = &drm_kn_ops;
	knlist_add(&f->f_selinfo.si_note, kn, 0);
	return 0;
}

static d_mmap_single_t drm_dev_map;
struct cdevsw drm_devsw = {
	.d_version = D_VERSION, .d_name = "drm",
	.d_fdopen = drm_fdopen, .d_ioctl = drm_dev_ioctl,
	.d_read = drm_dev_read, .d_poll = drm_dev_poll,
	.d_kqfilter = drm_dev_filter, .d_mmap_single = drm_dev_map
};

/* Key by the DRM offset object, as required by drm_pager_revoke.
 * There is one owner per live device pager, plus one transient reference
 * per allocation. An old dtor can overlap the next allocation. */
struct drm_view {
	RB_ENTRY(drm_view) node;
	struct sx populate;
	unsigned refs;
	struct vm_area_struct area;
};
static int
view_cmp(struct drm_view *a, struct drm_view *b)
{
	uintptr_t x = (uintptr_t)a->area.vm_private_data;
	uintptr_t y = (uintptr_t)b->area.vm_private_data;
	return (x > y) - (x < y);
}
RB_HEAD(drm_views, drm_view);
RB_GENERATE_STATIC(drm_views, drm_view, node, view_cmp);
static struct drm_views mappings = RB_INITIALIZER(&mappings);
static struct mtx index_lock;
MTX_SYSINIT(drm_devfs_index, &index_lock, "drm pager index", MTX_DEF);

static void
view_free(struct drm_view *v, bool established)
{
	struct vm_area_struct *a = &v->area;
	if (established && a->vm_ops && a->vm_ops->close)
		a->vm_ops->close(a);
	drm_mapping_drop(a->vm_file);
	sx_destroy(&v->populate);
	free(v, M_DRMOPEN);
	atomic_subtract_rel_int(&clients, 1);
}

static struct drm_view *
view_find(void *key, bool acquire)
{
	struct drm_view needle = { .area.vm_private_data = key }, *v;
	mtx_lock(&index_lock);
	v = RB_FIND(drm_views, &mappings, &needle);
	if (v && acquire)
		refcount_acquire(&v->refs);
	mtx_unlock(&index_lock);
	return v;
}

static void
view_drop(void *key)
{
	struct drm_view needle = { .area.vm_private_data = key }, *v;
	mtx_lock(&index_lock);
	v = RB_FIND(drm_views, &mappings, &needle);
	MPASS(v != NULL);
	if (refcount_release(&v->refs))
		RB_REMOVE(drm_views, &mappings, v);
	else
		v = NULL;
	mtx_unlock(&index_lock);
	if (v)
		view_free(v, true);
}

static int
view_ctor(void *key, vm_ooffset_t size, vm_prot_t prot, vm_ooffset_t off,
    struct ucred *cred, u_short *color)
{
	*color = 0;
	return view_find(key, true) ? 0 : EINVAL;
}

static int
view_populate(vm_object_t obj, vm_pindex_t idx, int access, vm_prot_t maxprot,
    vm_pindex_t *first, vm_pindex_t *last)
{
	/* Paging-in-progress pins the object and its ctor reference. */
	struct drm_view *v = view_find(obj->handle, false);
	struct vm_area_struct *a;
	int status = VM_PAGER_ERROR;

	if (!v)
		return VM_PAGER_BAD;
	a = &v->area;
	VM_OBJECT_WUNLOCK(obj);
	sx_xlock(&v->populate);
	struct vm_fault fault = { .vma = a, .address = IDX_TO_OFF(idx),
	    .flags = (access & VM_PROT_WRITE) ? FAULT_FLAG_WRITE : 0 };
	a->vm_obj = obj;
	/* vm_fault treats a non-OK populate return as a fatal fault.
	 * A contended source page must be retried after dropping our sx. */
retry:
	if (access & VM_PROT_WRITE)
		a->vm_flags |= VM_WRITE;
	a->vm_pfn_count = 0;
	a->vm_pfn_pcount = &a->vm_pfn_count;
	switch (a->vm_ops->fault(&fault)) {
	case VM_FAULT_NOPAGE:
		if (a->vm_pfn_count == 0) {
			sx_xunlock(&v->populate);
			kern_yield(PRI_USER);
			sx_xlock(&v->populate);
			goto retry;
		}
		*first = a->vm_pfn_first;
		*last = *first + a->vm_pfn_count - 1;
		status = VM_PAGER_OK;
		break;
	case VM_FAULT_OOM:
	case VM_FAULT_RETRY:
		status = VM_PAGER_AGAIN;
		break;
	case VM_FAULT_SIGBUS:
		status = VM_PAGER_ERROR;
		break;
	}
	sx_xunlock(&v->populate);
	VM_OBJECT_WLOCK(obj);
	return status;
}

static int
view_phys_fault(vm_object_t obj, vm_ooffset_t off, int prot, vm_page_t *page)
{
	struct drm_view *v = view_find(obj->handle, false);
	vm_paddr_t pa;
	vm_page_t fake;

	if (!v || off >= v->area.vm_len)
		return VM_PAGER_ERROR;
	pa = IDX_TO_OFF(v->area.vm_pfn) + off;
	if ((*page)->flags & PG_FICTITIOUS)
		vm_page_updatefake(*page, pa, obj->memattr);
	else {
		VM_OBJECT_WUNLOCK(obj);
		fake = vm_page_getfake(pa, obj->memattr);
		VM_OBJECT_WLOCK(obj);
		vm_page_replace(fake, obj, (*page)->pindex, *page);
		*page = fake;
	}
	vm_page_valid(*page);
	return VM_PAGER_OK;
}

static const struct cdev_pager_ops phys_ops = {
	.cdev_pg_ctor = view_ctor, .cdev_pg_dtor = view_drop,
	.cdev_pg_fault = view_phys_fault
};

static const struct cdev_pager_ops view_ops = {
	.cdev_pg_ctor = view_ctor, .cdev_pg_dtor = view_drop,
	.cdev_pg_populate = view_populate
};

static int
drm_dev_map(struct cdev *dev, vm_ooffset_t *offset, vm_size_t size,
    vm_object_t *object, int prot)
{
	struct linux_file *f = drm_client_file();
	struct drm_view *v, *prev;
	struct vm_area_struct *a;
	vm_memattr_t attr;
	vm_ooffset_t delta = 0;
	void *key;
	int error;

	if (!f || !f->f_op->mmap || !size || (*offset & (PAGE_SIZE - 1)))
		return EINVAL;
	atomic_add_int(&clients, 1);
	v = malloc(sizeof(*v), M_DRMOPEN, M_WAITOK | M_ZERO);
	sx_init(&v->populate, "drm view");
	refcount_init(&v->refs, 1);
	a = &v->area;
	a->vm_end = size;
	a->vm_pgoff = OFF_TO_IDX(*offset);
	a->vm_page_prot = prot & VM_PROT_ALL;
	a->vm_flags = (prot & VM_PROT_ALL) | VM_SHARED;
	a->vm_file = get_file(f);
	error = -f->f_op->mmap(f, a);
	if (error) {
		view_free(v, false);
		return error == ENODEV ? ENXIO : drm_status(error);
	}
	attr = pgprot2cachemode(a->vm_page_prot);
	key = a->vm_private_data;
	if (!a->vm_ops) {
		struct sglist *sg = sglist_alloc(1, M_WAITOK);
		error = sglist_append_phys(sg, IDX_TO_OFF(a->vm_pfn), a->vm_len);
		if (!error)
			*object = vm_pager_allocate(OBJT_SG, sg, a->vm_len,
			    prot, 0, curthread->td_ucred);
		sglist_free(sg);
		view_free(v, true);
		if (error)
			return error;
	} else {
		bool managed = a->vm_ops->fault != NULL;
		vm_size_t span = a->vm_end;
		if (managed && a->vm_pgoff <= OFF_TO_IDX(*offset))
			delta = *offset - IDX_TO_OFF(a->vm_pgoff);
		if (!key || delta > a->vm_end || size > a->vm_end - delta ||
		    (!managed && size > a->vm_len)) {
			view_free(v, true);
			return EINVAL;
		}
		mtx_lock(&index_lock);
		prev = RB_INSERT(drm_views, &mappings, v);
		if (prev)
			refcount_acquire(&prev->refs);
		mtx_unlock(&index_lock);
		if (prev) {
			bool match = prev->area.vm_ops == a->vm_ops &&
			    prev->area.vm_pgoff == a->vm_pgoff &&
			    (managed || prev->area.vm_pfn == a->vm_pfn) &&
			    pgprot2cachemode(prev->area.vm_page_prot) == attr;
			if (match) {
				sx_xlock(&prev->populate);
				/* Do not widen a live callback beyond its pager. */
				if (prev->area.vm_end != span)
					match = false;
				if (match)
					prev->area.vm_flags |= a->vm_flags & VM_WRITE;
				sx_xunlock(&prev->populate);
			}
			view_free(v, true);
			if (!match) {
				view_drop(key);
				return EINVAL;
			}
		}
		*object = cdev_pager_allocate(key,
		    managed ? OBJT_MGTDEVICE : OBJT_DEVICE,
		    managed ? &view_ops : &phys_ops,
		    span, prot, 0, curthread->td_ucred);
		view_drop(key);
	}
	if (!*object)
		return ENOMEM;
	if (attr != VM_MEMATTR_DEFAULT) {
		VM_OBJECT_WLOCK(*object);
		if ((*object)->memattr != attr)
			vm_object_set_memattr(*object, attr);
		VM_OBJECT_WUNLOCK(*object);
	}
	*offset = delta;
	return 0;
}
