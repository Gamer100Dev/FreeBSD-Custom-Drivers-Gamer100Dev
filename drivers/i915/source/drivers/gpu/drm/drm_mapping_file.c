/* SPDX-License-Identifier: MIT */
/* The VMA adapter takes its own reference and expects a linux_file layout.
 * Retain its malloc type and grace domain when publishing to that adapter. */
#include <drm/drm_heap.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/file.h>
#include <sys/event.h>
#include <sys/refcount.h>
#include <vm/vm.h>
#include <vm/vm_object.h>
#include <linux/anon_inodes.h>
#include <linux/slab.h>
#include <linux/rcupdate.h>
#include <linux/poll.h>
#include <drm/drm_mapping_file.h>

#undef file
struct linux_file *
drm_mapping_file(const struct file_operations *ops, void *owner)
{
	struct linux_file *f;

	f = malloc(sizeof(*f), M_DRMHEAP, M_WAITOK | M_ZERO);
	refcount_init(&f->f_count, 1);
	mtx_init(&f->f_kqlock, "drm file events", NULL, MTX_DEF);
	knlist_init_mtx(&f->f_selinfo.si_note, &f->f_kqlock);
	f->f_op = ops;
	f->private_data = owner;
	f->f_mode = FMODE_READ;
	return f;
}

/* Only for an unpublished allocation. It has no users or release hook
 * obligations yet and can be reclaimed without waiting for readers. */
void
drm_mapping_discard(struct linux_file *f)
{
	MPASS(f->f_count == 1 && !f->_file && !f->f_shmem);
	knlist_destroy(&f->f_selinfo.si_note);
	mtx_destroy(&f->f_kqlock);
	free(f, M_DRMHEAP);
}

void
drm_mapping_drop(struct linux_file *f)
{
	if (!f)
		return;
	if (f->_file) {
		fdrop(f->_file, curthread);
		return;
	}
	if (!refcount_release(&f->f_count))
		return;
	if (f->f_op && f->f_op->release)
		f->f_op->release(f->f_vnode, f);
	if (f->f_shmem)
		vm_object_deallocate(f->f_shmem);
	kfree_rcu(f, rcu);
}

/* The cdev adapter removes the embedded entry on last close. Link it
 * exactly once under the producer lock, then rearm by changing a single
 * state word. A poller checks the actual data after registration. */
static int
drm_event_notify(wait_queue_t *entry, unsigned int mode, int flags, void *key)
{
	struct linux_file *f = container_of(entry, struct linux_file,
	    f_wait_queue.wq);

	if (!atomic_cmpset_int(&f->f_wait_queue.state.counter,
	    LINUX_FWQ_STATE_QUEUED, LINUX_FWQ_STATE_READY))
		return 0;
	selwakeup(&f->f_selinfo);
	mtx_lock(&f->f_kqlock);
	f->f_kqflags |= LINUX_KQ_FLAG_NEED_READ | LINUX_KQ_FLAG_NEED_WRITE;
	KNOTE_LOCKED(&f->f_selinfo.si_note, 1);
	mtx_unlock(&f->f_kqlock);
	return 1;
}

void
drm_event_watch(struct linux_file *f, struct wait_queue_head *head,
    struct poll_table_struct *table)
{
	struct linux_file_wait_queue *watch = &f->f_wait_queue;

	/* The native cdev select path passes 1. Kqueue rescans pass NULL. */
	if ((uintptr_t)table == 1)
		selrecord(curthread, &f->f_selinfo);
	if (atomic_load_acq_int(&watch->state.counter) == LINUX_FWQ_STATE_INIT) {
		mtx_lock(&head->lock);
		if (atomic_read(&watch->state) == LINUX_FWQ_STATE_INIT) {
			watch->wqh = head;
			watch->wq.func = drm_event_notify;
			list_add(&watch->wq.entry, &head->head);
			atomic_store_rel_int(&watch->state.counter, LINUX_FWQ_STATE_QUEUED);
		}
		mtx_unlock(&head->lock);
	}
	MPASS(watch->wqh == head);
	atomic_cmpset_int(&watch->state.counter, LINUX_FWQ_STATE_READY,
	    LINUX_FWQ_STATE_QUEUED);
}
