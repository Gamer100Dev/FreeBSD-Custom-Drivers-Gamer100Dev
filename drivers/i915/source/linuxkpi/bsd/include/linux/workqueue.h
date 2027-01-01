/* SPDX-License-Identifier: MIT */
#ifndef DRM_BSD_JOBS_H
#define DRM_BSD_JOBS_H
#include_next <linux/workqueue.h>
#if defined(DRM_NATIVE_FREEBSD) && defined(DRM_USE_JOBS)
#include <drm/drm_call.h>
static inline struct work_struct *drm_job_swap(struct work_struct *job)
{
	struct drm_call *state = drm_call_state(true);
	struct work_struct *old;

	MPASS(state != NULL);
	old = state->job;
	state->job = job;
	return old;
}
static inline struct work_struct *drm_job_current(void)
{
	struct drm_call *state = drm_call_state(false);
	return state ? state->job : NULL;
}
#undef current_work
#define current_work() drm_job_current()
/* Preserve embedded object layouts. Only DRM and i915 own these jobs. */
extern struct workqueue_struct *drm_short_jobs, *drm_long_jobs, *drm_fast_jobs;
int drm_jobs_start(void);
void drm_jobs_stop(void);
struct workqueue_struct *drm_jobs_create(const char *, int, unsigned);
void drm_jobs_destroy(struct workqueue_struct *);
void drm_job_init(struct work_struct *, work_func_t);
void drm_timer_init(struct delayed_work *, work_func_t);
bool drm_job_post(int, struct workqueue_struct *, struct work_struct *);
bool drm_timer_post(int, struct workqueue_struct *, struct delayed_work *, unsigned long, bool);
bool drm_job_cancel(struct work_struct *, bool, bool);
bool drm_job_flush(struct work_struct *, bool);
bool drm_job_after_grace(struct workqueue_struct *, struct rcu_work *);
bool drm_job_pending(struct work_struct *);
bool drm_job_busy(struct work_struct *);
#define system_wq drm_short_jobs
#define system_unbound_wq drm_short_jobs
#define system_long_wq drm_long_jobs
#define system_highpri_wq drm_fast_jobs
#define system_power_efficient_wq drm_short_jobs
#define system_percpu_wq drm_short_jobs
#undef INIT_WORK
#define INIT_WORK(w,f) drm_job_init(w,f)
#undef INIT_DELAYED_WORK
#define INIT_DELAYED_WORK(w,f) drm_timer_init(w,f)
#undef INIT_DELAYED_WORK_ONSTACK
#define INIT_DELAYED_WORK_ONSTACK(w,f) drm_timer_init(w,f)
#undef queue_work_on
#define queue_work_on(c,q,w) drm_job_post(c,q,w)
#undef queue_work
#define queue_work(q,w) queue_work_on(WORK_CPU_UNBOUND,q,w)
#undef schedule_work
#define schedule_work(w) queue_work(system_wq,w)
#undef schedule_work_on
#define schedule_work_on(c,w) queue_work_on(c,system_wq,w)
#undef queue_delayed_work_on
#define queue_delayed_work_on(c,q,d,t) drm_timer_post(c,q,d,t,false)
#undef queue_delayed_work
#define queue_delayed_work(q,d,t) queue_delayed_work_on(WORK_CPU_UNBOUND,q,d,t)
#undef schedule_delayed_work
#define schedule_delayed_work(d,t) queue_delayed_work(system_wq,d,t)
#undef schedule_delayed_work_on
#define schedule_delayed_work_on(c,d,t) queue_delayed_work_on(c,system_wq,d,t)
#undef mod_delayed_work_on
#define mod_delayed_work_on(c,q,d,t) drm_timer_post(c,q,d,t,true)
#undef alloc_workqueue
#define alloc_workqueue(n,f,c) drm_jobs_create(n,c,f)
#undef alloc_ordered_workqueue
#define alloc_ordered_workqueue(n,f) drm_jobs_create(n,1,f)
#undef create_workqueue
#define create_workqueue(n) drm_jobs_create(n,mp_ncpus,0)
#undef create_singlethread_workqueue
#define create_singlethread_workqueue(n) drm_jobs_create(n,1,0)
#undef destroy_workqueue
#define destroy_workqueue(q) drm_jobs_destroy(q)
#undef work_pending
#define work_pending(w) drm_job_pending(w)
#undef delayed_work_pending
#define delayed_work_pending(d) drm_job_pending(&(d)->work)
#undef work_busy
#define work_busy(w) drm_job_busy(w)
#undef queue_rcu_work
#define queue_rcu_work(q,r) drm_job_after_grace(q,r)
#undef flush_work
#define flush_work(w) drm_job_flush(w,false)
#undef flush_delayed_work
#define flush_delayed_work(d) drm_job_flush(&(d)->work,true)
#undef cancel_work
#define cancel_work(w) drm_job_cancel(w,false,false)
#undef cancel_work_sync
#define cancel_work_sync(w) drm_job_cancel(w,false,true)
#undef cancel_delayed_work
#define cancel_delayed_work(d) drm_job_cancel(&(d)->work,true,false)
#undef cancel_delayed_work_sync
#define cancel_delayed_work_sync(d) drm_job_cancel(&(d)->work,true,true)
#endif
#endif
