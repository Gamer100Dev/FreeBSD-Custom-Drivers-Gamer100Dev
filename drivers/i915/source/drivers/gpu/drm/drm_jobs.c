/* SPDX-License-Identifier: MIT */
/* DRM-owned taskqueues. The native task, callout and function pointer are
 * embedded in the public work layout. No allocation on post or requeue.
 * Each address maps to one spin interlock, including across queue changes.
 * Locks nest stripe -> callout/taskqueue. No callback runs under a stripe.
 */
#include <drm/drm_heap.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/malloc.h>
#include <sys/proc.h>
#include <sys/sched.h>
#include <sys/smp.h>
#include <sys/taskqueue.h>
#include <linux/workqueue.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>

static MALLOC_DEFINE(M_DRMJOBS, "drmjobs", "DRM taskqueue owners");
struct workqueue_struct *drm_short_jobs, *drm_long_jobs, *drm_fast_jobs;

struct job_pool {
	struct workqueue_struct queue;
	volatile u_int handoffs; /* accepted jobs temporarily outside the queue */
};
#define HANDOFF(q) (&container_of((q), struct job_pool, queue)->handoffs)
enum job_state { FREE_JOB, ON_TIMER, ON_QUEUE, AFTER_RUN, AFTER_RCU, RETIME, SUPPRESS };
struct execution {
	LIST_ENTRY(execution) link;
	struct work_struct *job;
	bool replay;
};
struct barrier {
	LIST_ENTRY(barrier) link;
	struct work_struct *job;
	struct execution *run;
	bool cancel, done;
};
struct stripe {
	struct mtx lock;
	struct { struct execution *lh_first; } active;
	struct { struct barrier *lh_first; } waiting;
	STAILQ_HEAD(, task) timers;
};
static bool jobs_live;
static struct stripe stripes[64] __aligned(CACHE_LINE_SIZE);

static struct stripe *
owner(struct work_struct *w)
{
	uintptr_t addr = (uintptr_t)w;
	return &stripes[((addr >> 5) ^ (addr >> 12)) % nitems(stripes)];
}

static struct execution *
running(struct stripe *s, struct work_struct *w)
{
	struct execution *r;

	LIST_FOREACH(r, &s->active, link)
		if (r->job == w)
			return r;
	return NULL;
}

static bool
blocked(struct stripe *s, struct work_struct *w)
{
	struct barrier *b;

	LIST_FOREACH(b, &s->waiting, link)
		if (b->job == w && b->cancel)
			return true;
	return false;
}

/* A barrier follows either a particular execution or the next pending
 * invocation. Completion never examines a job that may have freed itself. */
static void
complete_barriers(struct stripe *s, struct work_struct *w, struct execution *r)
{
	struct barrier *b;

	LIST_FOREACH(b, &s->waiting, link) {
		if (b->job == w && b->run == r && !b->done) {
			b->done = true;
			wakeup(b);
		}
	}
}

static void
join_locked(struct stripe *s, struct work_struct *w, struct execution *r,
    bool cancel)
{
	struct barrier b = { .job = w, .run = r, .cancel = cancel };

	LIST_INSERT_HEAD(&s->waiting, &b, link);
	while (!b.done)
		msleep_spin(&b, &s->lock, "drmjoin", 0);
	LIST_REMOVE(&b, link);
}

static void
publish(struct stripe *s, struct work_struct *w)
{
	struct execution *r = running(s, w);

	if (r) {
		atomic_add_int(HANDOFF(w->work_queue), 1);
		r->replay = true;
		atomic_set(&w->state, AFTER_RUN);
	} else {
		atomic_set(&w->state, ON_QUEUE);
		taskqueue_enqueue(w->work_queue->taskqueue, &w->work_task);
	}
}

static void arm_timer(struct stripe *, struct work_struct *, unsigned long);

static void
dispatch(void *arg, int pending)
{
	struct work_struct *w = arg;
	struct stripe *s = owner(w);
	struct execution r = { .job = w };
	struct barrier *b;
	struct work_struct *saved;
	work_func_t fn;
	bool bound = false;
	int cpu;

	mtx_lock_spin(&s->lock);
	/* Synchronous cancellation owns a task already dequeued by the
	 * native worker. Acknowledge it before touching any callback data. */
	if (atomic_read(&w->state) == SUPPRESS) {
		atomic_set(&w->state, FREE_JOB);
		complete_barriers(s, w, NULL);
		mtx_unlock_spin(&s->lock);
		return;
	}
	if (atomic_read(&w->state) == RETIME) {
		struct workqueue_struct *dst = w->work_queue;
		long left = to_delayed_work(w)->timer.expires - ticksl;

		if (left > 0 && !atomic_read(&dst->draining))
			arm_timer(s, w, left);
		else
			publish(s, w);
		atomic_subtract_rel_int(HANDOFF(dst), 1);
		mtx_unlock_spin(&s->lock);
		return;
	}
	MPASS(atomic_read(&w->state) == ON_QUEUE);
	LIST_INSERT_HEAD(&s->active, &r, link);
	LIST_FOREACH(b, &s->waiting, link)
		if (b->job == w && !b->run && !b->done)
			b->run = &r;
	cpu = w->target_cpu;
	fn = w->func;
	atomic_set(&w->state, FREE_JOB);
	mtx_unlock_spin(&s->lock);

	saved = drm_job_swap(w);
	if ((unsigned)cpu < MAXCPU && !CPU_ABSENT(cpu)) {
		thread_lock(curthread);
		if (!sched_is_bound(curthread) && !curthread->td_pinned) {
			sched_bind(curthread, cpu);
			bound = true;
		}
		thread_unlock(curthread);
	}
	fn(w);
	drm_job_swap(saved);
	if (bound) {
		thread_lock(curthread);
		sched_unbind(curthread);
		thread_unlock(curthread);
	}

	mtx_lock_spin(&s->lock);
	LIST_REMOVE(&r, link);
	complete_barriers(s, w, &r);
	/* Only an accepted, still-owned replay permits dereferencing w. */
	if (r.replay) {
		struct workqueue_struct *dst = w->work_queue;
		publish(s, w);
		atomic_subtract_rel_int(HANDOFF(dst), 1);
	}
	mtx_unlock_spin(&s->lock);
}

void
drm_job_init(struct work_struct *w, work_func_t fn)
{
	w->func = fn;
	w->work_queue = NULL;
	w->target_cpu = WORK_CPU_UNBOUND;
	atomic_set(&w->state, FREE_JOB);
	TASK_INIT(&w->work_task, 0, dispatch, w);
}

void
drm_timer_init(struct delayed_work *d, work_func_t fn)
{
	drm_job_init(&d->work, fn);
	d->timer.expires = 0;
	callout_init_mtx(&d->timer.callout, &owner(&d->work)->lock, 0);
}

static void
expire(void *arg)
{
	struct work_struct *w = arg;
	struct stripe *s = owner(w);

	mtx_assert(&s->lock, MA_OWNED);
	STAILQ_REMOVE(&s->timers, &w->work_task, task, ta_link);
	publish(s, w);
}

/* Claim only pending work. A task already dequeued owns its invocation. */
static bool
withdraw(struct stripe *s, struct work_struct *w)
{
	struct execution *r;
	u_int pending;

	switch (atomic_read(&w->state)) {
	case ON_TIMER:
		callout_stop(&to_delayed_work(w)->timer.callout);
		STAILQ_REMOVE(&s->timers, &w->work_task, task, ta_link);
		break;
	case AFTER_RUN:
		r = running(s, w);
		MPASS(r != NULL && r->replay);
		r->replay = false;
		atomic_subtract_rel_int(HANDOFF(w->work_queue), 1);
		break;
	case ON_QUEUE:
		taskqueue_cancel(w->work_queue->taskqueue, &w->work_task, &pending);
		if (!pending)
			return false;
		break;
	default:
		return false;
	}
	atomic_set(&w->state, FREE_JOB);
	return true;
}

static void
arm_timer(struct stripe *s, struct work_struct *w, unsigned long ticks_left)
{
	struct delayed_work *d;

	d = to_delayed_work(w);
	ticks_left = MIN(ticks_left, INT_MAX);
	d->timer.expires = ticksl + ticks_left;
	atomic_set(&w->state, ON_TIMER);
	STAILQ_INSERT_TAIL(&s->timers, &w->work_task, ta_link);
	callout_reset_on(&d->timer.callout, ticks_left, expire, w,
	    (unsigned)w->target_cpu < MAXCPU && !CPU_ABSENT(w->target_cpu) ?
	    w->target_cpu : -1);
}

static bool
post(int cpu, struct workqueue_struct *q, struct work_struct *w,
    unsigned long ticks_left, bool modify)
{
	struct stripe *s = owner(w);
	struct delayed_work *d;
	bool was_pending = false;

	mtx_lock_spin(&s->lock);
	if (atomic_read(&q->draining) || blocked(s, w))
		goto reject;
	if (atomic_read(&w->state) != FREE_JOB) {
		if (!modify)
			goto reject;
		if (!withdraw(s, w)) {
			/* Dequeued, but dispatch has not acquired our lock. */
			if (atomic_read(&w->state) == AFTER_RCU)
				goto reject;
			atomic_add_int(HANDOFF(q), 1);
			if (atomic_read(&w->state) == RETIME)
				atomic_subtract_rel_int(HANDOFF(w->work_queue), 1);
			w->work_queue = q;
			w->target_cpu = cpu;
			d = to_delayed_work(w);
			d->timer.expires = ticksl + MIN(ticks_left, INT_MAX);
			atomic_set(&w->state, RETIME);
			mtx_unlock_spin(&s->lock);
			return true;
		}
		was_pending = true;
	}
	w->work_queue = q;
	w->target_cpu = cpu;
	if (ticks_left)
		arm_timer(s, w, ticks_left);
	else
		publish(s, w);
	mtx_unlock_spin(&s->lock);
	return !modify || was_pending;
reject:
	mtx_unlock_spin(&s->lock);
	return false;
}

bool
drm_job_post(int cpu, struct workqueue_struct *q, struct work_struct *w)
{
	return post(cpu, q, w, 0, false);
}

bool
drm_timer_post(int cpu, struct workqueue_struct *q, struct delayed_work *d,
    unsigned long delay, bool modify)
{
	return post(cpu, q, &d->work, delay, modify);
}

bool
drm_job_pending(struct work_struct *w)
{
	return atomic_read(&w->state) != FREE_JOB;
}

bool
drm_job_busy(struct work_struct *w)
{
	struct stripe *s = owner(w);
	bool busy;

	mtx_lock_spin(&s->lock);
	busy = drm_job_pending(w) || running(s, w);
	mtx_unlock_spin(&s->lock);
	return busy;
}

bool
drm_job_cancel(struct work_struct *w, bool delayed, bool sync)
{
	struct stripe *s = owner(w);
	struct execution *r;
	bool removed;

	mtx_lock_spin(&s->lock);
	r = running(s, w);
	removed = withdraw(s, w);
	if (sync && !removed && (atomic_read(&w->state) == RETIME ||
	    atomic_read(&w->state) == ON_QUEUE)) {
		if (atomic_read(&w->state) == RETIME)
			atomic_subtract_rel_int(HANDOFF(w->work_queue), 1);
		atomic_set(&w->state, SUPPRESS);
		join_locked(s, w, NULL, true);
		mtx_unlock_spin(&s->lock);
		return true;
	}
	if (removed) {
		struct barrier *b;
		LIST_FOREACH(b, &s->waiting, link)
			if (b->job == w && !b->run && !b->done)
				b->run = r;
		if (!r)
			complete_barriers(s, w, NULL);
	}
	if (sync && (r || drm_job_pending(w)))
		join_locked(s, w, r, true);
	mtx_unlock_spin(&s->lock);
	return removed;
}

bool
drm_job_flush(struct work_struct *w, bool delayed)
{
	struct stripe *s = owner(w);
	struct execution *r;
	bool busy;

	mtx_lock_spin(&s->lock);
	if (delayed && atomic_read(&w->state) == RETIME)
		to_delayed_work(w)->timer.expires = ticksl;
	if (delayed && atomic_read(&w->state) == ON_TIMER) {
		withdraw(s, w);
		publish(s, w);
	}
	r = drm_job_pending(w) ? NULL : running(s, w);
	busy = r || drm_job_pending(w);
	if (busy)
		join_locked(s, w, r, false);
	mtx_unlock_spin(&s->lock);
	return busy;
}

static void
grace_done(struct rcu_head *h)
{
	struct work_struct *w = &container_of(h, struct rcu_work, rcu)->work;
	struct stripe *s = owner(w);

	mtx_lock_spin(&s->lock);
	publish(s, w);
	atomic_subtract_rel_int(HANDOFF(w->work_queue), 1);
	mtx_unlock_spin(&s->lock);
}

bool
drm_job_after_grace(struct workqueue_struct *q, struct rcu_work *rw)
{
	struct work_struct *w = &rw->work;
	struct stripe *s = owner(w);

	mtx_lock_spin(&s->lock);
	if (atomic_read(&q->draining) || drm_job_pending(w) || blocked(s, w)) {
		mtx_unlock_spin(&s->lock);
		return false;
	}
	w->work_queue = q;
	w->target_cpu = WORK_CPU_UNBOUND;
	atomic_add_int(HANDOFF(q), 1);
	atomic_set(&w->state, AFTER_RCU);
	mtx_unlock_spin(&s->lock);
	call_rcu(&rw->rcu, grace_done);
	return true;
}

/* Deferred frees have no per-item allocation, even under VM pressure.
 * Each producer publishes its link before the empty-to-nonempty kick.
 * A consumer detaches a whole batch. A concurrent new batch receives a
 * separate kick, and never shares links with a draining batch. */
struct disposal {
	struct task task;
	volatile uintptr_t first;
} __aligned(CACHE_LINE_SIZE);
static struct disposal bins[64];

static void
release_list(void *arg, int pending)
{
	struct disposal *bin = arg;
	void *ptr, *next;

	ptr = (void *)atomic_swap_ptr(&bin->first, 0);
	while (ptr) {
		next = *(void **)ptr;
		free(ptr, M_DRMHEAP);
		ptr = next;
	}
}

void
drm_release_batch(const void *p)
{
	void *ptr = __DECONST(void *, p);
	struct disposal *bin;
	uintptr_t first;

	if (ZERO_OR_NULL_PTR(ptr))
		return;
	if (__predict_true(curthread->td_critnest == 0)) {
		free(ptr, M_DRMHEAP);
		return;
	}
	bin = &bins[PCPU_GET(cpuid) % nitems(bins)];
	do {
		first = atomic_load_ptr(&bin->first);
		*(void **)ptr = (void *)first;
	} while (!atomic_cmpset_rel_ptr(&bin->first, first, (uintptr_t)ptr));
	if (!first)
		taskqueue_enqueue(drm_long_jobs->taskqueue, &bin->task);
}

struct workqueue_struct *
drm_jobs_create(const char *name, int threads, unsigned flags)
{
	struct job_pool *pool;
	struct workqueue_struct *q;
	int limit = MAX(4, mp_ncpus + 1);

	pool = malloc(sizeof(*pool), M_DRMJOBS, M_WAITOK | M_ZERO);
	q = &pool->queue;
	if (threads <= 0 || threads > limit)
		threads = limit;
	q->taskqueue = taskqueue_create_fast(name, M_WAITOK,
	    taskqueue_thread_enqueue, &q->taskqueue);
	if (!q->taskqueue || taskqueue_start_threads(&q->taskqueue, threads,
	    flags & WQ_HIGHPRI ? PRI_MIN_KERN : PWAIT, "%s", name)) {
		if (q->taskqueue)
			taskqueue_free(q->taskqueue);
		free(pool, M_DRMJOBS);
		return NULL;
	}
	return q;
}

static void
drain_pool(struct workqueue_struct *q)
{
	struct job_pool *pool;
	struct stripe *s;
	struct task *t, *next;
	struct work_struct *w;

	if (!q)
		return;
	pool = container_of(q, struct job_pool, queue);
	atomic_inc(&q->draining);
	/* Owners have disconnected producers. Serialize with in-progress
	 * posts, and promote any accepted timers before releasing the pool. */
	for (unsigned i = 0; i < nitems(stripes); i++) {
		s = &stripes[i];
		mtx_lock_spin(&s->lock);
		STAILQ_FOREACH_SAFE(t, &s->timers, ta_link, next) {
			w = t->ta_context;
			if (w->work_queue == q) {
				withdraw(s, w);
				publish(s, w);
			}
		}
		mtx_unlock_spin(&s->lock);
	}
	while (atomic_load_acq_int(&pool->handoffs))
		pause("drmhandoff", 1);
	taskqueue_quiesce(q->taskqueue);
}

static void
release_pool(struct workqueue_struct *q)
{
	struct job_pool *pool;

	if (!q)
		return;
	pool = container_of(q, struct job_pool, queue);
	taskqueue_free(q->taskqueue);
	free(pool, M_DRMJOBS);
}

void
drm_jobs_destroy(struct workqueue_struct *q)
{
	drain_pool(q);
	release_pool(q);
}

void
drm_jobs_stop(void)
{
	if (!jobs_live)
		return;
	jobs_live = false;
	/* Keep all pool addresses valid until the last callback exits.
	 * The long pool also handles frees from the other two pools. */
	drain_pool(drm_fast_jobs);
	drain_pool(drm_short_jobs);
	drain_pool(drm_long_jobs);
	release_pool(drm_fast_jobs);
	release_pool(drm_short_jobs);
	release_pool(drm_long_jobs);
	drm_short_jobs = drm_fast_jobs = drm_long_jobs = NULL;
	for (unsigned i = 0; i < nitems(stripes); i++)
		mtx_destroy(&stripes[i].lock);
}

int
drm_jobs_start(void)
{
	for (unsigned i = 0; i < nitems(stripes); i++) {
		mtx_init(&stripes[i].lock, "drm job", NULL, MTX_SPIN);
		LIST_INIT(&stripes[i].active);
		LIST_INIT(&stripes[i].waiting);
		STAILQ_INIT(&stripes[i].timers);
	}
	for (unsigned i = 0; i < nitems(bins); i++)
		TASK_INIT(&bins[i].task, 0, release_list, &bins[i]);
	jobs_live = true;
	drm_short_jobs = drm_jobs_create("drm_job", 0, 0);
	drm_long_jobs = drm_jobs_create("drm_long", 0, 0);
	drm_fast_jobs = drm_jobs_create("drm_fast", 2, WQ_HIGHPRI);
	if (drm_short_jobs && drm_long_jobs && drm_fast_jobs)
		return 0;
	drm_jobs_stop();
	return -ENOMEM;
}
