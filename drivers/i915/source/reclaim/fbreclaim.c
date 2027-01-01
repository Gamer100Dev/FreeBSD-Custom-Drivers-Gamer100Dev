/* SPDX-License-Identifier: BSD-2-Clause */
/* Shared preemptible read domain. Each outer read pins its thread to
 * a per-CPU bank. Readers joining after a flip do not extend the wait.
 * No object lookup, worker handoff or allocation in a read section. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/malloc.h>
#include <sys/proc.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/sx.h>
#include <sys/sched.h>
#include <sys/smp.h>
#include <sys/sysctl.h>
#include <sys/kdb.h>
#include <sys/taskqueue.h>
#include "fbreclaim.h"
MALLOC_DEFINE(M_DRMHEAP, "drmheap", "Native graphics shared storage");
struct fb_retired;
struct fb_batch {
	struct task work;
	struct fb_retired *head, *tail;
};
static struct fb_batch retirements;

static MALLOC_DEFINE(M_FBREADER, "fbreader", "Deferred reclamation readers");
struct bank {
	struct mtx lock;
	unsigned count[2];
	bool waiting[2];
} __aligned(CACHE_LINE_SIZE);
static struct bank banks[MAXCPU];
static struct sx writers;
static struct mtx pending;
static volatile unsigned phase;
static unsigned *slots;
static int capacity;
static struct taskqueue *worker;

/* kern_thread.c allocates tid from [NO_PID, NO_PID + kern.maxthread).
 * No lockless borrowing across threads. Interrupts nest on their own
 * thread or on a critical-section protected slot. */
static inline unsigned *
reader_slot(void)
{
	unsigned i = (unsigned)curthread->td_tid - NO_PID;

	KASSERT(i < (unsigned)capacity, ("invalid reader tid %u", i));
	return &slots[i];
}

bool
fb_read_held(void)
{
	return !SCHEDULER_STOPPED() && !kdb_active && *reader_slot() != 0;
}

void
fb_read_enter(void)
{
	struct bank *b;
	unsigned *slot, p;

	if (__predict_false(SCHEDULER_STOPPED() || kdb_active))
		return;
	critical_enter();
	slot = reader_slot();
	if (*slot == 0) {
		sched_pin();
		b = &banks[PCPU_GET(cpuid)];
		mtx_lock_spin(&b->lock);
		p = atomic_load_acq_int(&phase);
		b->count[p]++;
		*slot = 2 | p;
		mtx_unlock_spin(&b->lock);
	} else {
		MPASS(*slot <= UINT_MAX - 2);
		*slot += 2;
	}
	critical_exit();
}

void
fb_read_exit(void)
{
	struct bank *b;
	unsigned *slot, p;

	if (__predict_false(SCHEDULER_STOPPED() || kdb_active))
		return;
	critical_enter();
	slot = reader_slot();
	MPASS(*slot >= 2);
	*slot -= 2;
	if (*slot < 2) {
		p = *slot;
		*slot = 0;
		b = &banks[PCPU_GET(cpuid)];
		mtx_lock_spin(&b->lock);
		MPASS(b->count[p] > 0);
		if (--b->count[p] == 0 && b->waiting[p])
			wakeup(&b->count[p]);
		mtx_unlock_spin(&b->lock);
		sched_unpin();
	}
	critical_exit();
}

void
fb_grace_wait(void)
{
	int cpu;
	unsigned old;
	struct bank *b;

	if (SCHEDULER_STOPPED() || kdb_active)
		return;
	MPASS(!fb_read_held());
	DROP_GIANT();
	sx_xlock(&writers);
	old = phase;
	atomic_store_rel_int(&phase, old ^ 1);
	/* Taking every local lock also orders readers that sampled the old
	 * phase just before the flip, including preempted entrants. */
	CPU_FOREACH(cpu) {
		b = &banks[cpu];
		mtx_lock_spin(&b->lock);
		b->waiting[old] = true;
		while (b->count[old])
			msleep_spin(&b->count[old], &b->lock, "fbgrace", 0);
		b->waiting[old] = false;
		mtx_unlock_spin(&b->lock);
	}
	sx_xunlock(&writers);
	PICKUP_GIANT();
}

/* The embedding ABI reserves two words. One task per producer group,
 * serialized by a single worker. Never inspect a node after its callback. */
struct fb_retired {
	struct fb_retired *next;
	fb_done_t done;
};

static void
release_batch(void *arg, int npending)
{
	struct fb_batch *q = arg;
	struct fb_retired *item, *next;

	mtx_lock_spin(&pending);
	item = q->head;
	q->head = q->tail = NULL;
	mtx_unlock_spin(&pending);
	fb_grace_wait();
	for (; item; item = next) {
		next = item->next;
		/* The shared two-word ABI reserves values below 4096 for
		 * the embedded slot offset in a deferred free. */
		uintptr_t offset = (uintptr_t)item->done;
		if (offset < 4096)
			free((char *)item - offset, M_DRMHEAP);
		else
			item->done((struct rcu_head *)item);
	}
}

void
fb_retire(struct rcu_head *slot, fb_done_t done)
{
	struct fb_batch *q = &retirements;
	struct fb_retired *item = (void *)slot;

	item->next = NULL;
	item->done = done;
	mtx_lock_spin(&pending);
	if (q->tail) {
		q->tail->next = item;
		q->tail = item;
	} else {
		q->head = q->tail = item;
		if (worker)
			taskqueue_enqueue(worker, &q->work);
	}
	mtx_unlock_spin(&pending);
}

void
fb_grace_drain(void)
{
	struct taskqueue *active;

	/* Snapshot the published queue with the same lock as producers. */
	mtx_lock_spin(&pending);
	active = worker;
	mtx_unlock_spin(&pending);
	if (active)
		taskqueue_drain_all(active);
	else
		release_batch(&retirements, 1);
}

/* Built into the candidate kernel. Allocate the reader table after
 * proc0 has fixed the TID bounds. No allocation in reader context.
 * Callbacks published before taskqueues start are kicked at startup. */
static void
init_readers(void *unused)
{
	size_t n = sizeof(capacity);
	int cpu, error;

	error = kernel_sysctlbyname(curthread, "kern.maxthread",
	    &capacity, &n, NULL, 0, NULL, 0);
	if (error || n != sizeof(capacity) || capacity <= 0)
		panic("fb reader table size unavailable (%d)", error);
	slots = mallocarray(capacity, sizeof(*slots), M_FBREADER,
	    M_WAITOK | M_ZERO);
	TASK_INIT(&retirements.work, 0, release_batch, &retirements);
	sx_init(&writers, "fb grace writer");
	mtx_init(&pending, "fb pending", NULL, MTX_SPIN);
	for (cpu = 0; cpu < MAXCPU; ++cpu)
		mtx_init(&banks[cpu].lock, "fb reader", NULL, MTX_SPIN);
}

static void
start_worker(void *unused)
{
	/* FreeBSD passes the pointer-to-pointer to the new thread.
	 * Keep it alive for the lifetime of the queue. Publish worker
	 * under pending only after the thread has started successfully. */
	static struct taskqueue *q;

	q = taskqueue_create_fast("fbretire", M_WAITOK,
	    taskqueue_thread_enqueue, &q);
	if (q == NULL || taskqueue_start_threads(&q, 1, PWAIT, "fbretire"))
		panic("cannot create fbretire");
	mtx_lock_spin(&pending);
	worker = q;
	if (retirements.head)
		taskqueue_enqueue(worker, &retirements.work);
	mtx_unlock_spin(&pending);
}

SYSINIT(fbreaders, SI_SUB_INTRINSIC, SI_ORDER_SECOND, init_readers, NULL);
SYSINIT(fbworker, SI_SUB_TASKQ, SI_ORDER_FIRST, start_worker, NULL);
MODULE_VERSION(fbreclaim, 1);
