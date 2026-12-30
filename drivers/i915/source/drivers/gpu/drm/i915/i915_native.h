/* SPDX-License-Identifier: MIT */
#ifndef I915_NATIVE_H
#define I915_NATIVE_H
#include <linux/ktime.h>

static inline u64 native_now(void)
{
	struct timespec ts;

	nanouptime(&ts);
	return (u64)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

struct drm_i915_private;
struct intel_breadcrumbs;
struct i915_request;

extern int i915_frame_pid;
u64 i915_frame_open(void);
void i915_frame_record(u64, unsigned int, struct i915_request *, u64);
enum frame_event {
	FR_ENTER = 1, FR_CACHE, FR_CREATE, FR_ADD, FR_READY, FR_DISPATCH,
	FR_SEND, FR_COMPLETE, FR_SIGNAL, FR_RETIRE, FR_SLEEP, FR_WAKE,
	FR_RING_WAIT, FR_RING_READY, FR_EXIT, FR_CONTEXT, FR_VMA, FR_PIN,
	FR_IOCTL_BEGIN, FR_IOCTL_END
};
#define frame_rq(r, event) do { \
	if (unlikely(READ_ONCE(i915_frame_pid)) && (r)->frame_cookie) \
		i915_frame_record((r)->frame_cookie, event, r, 0); \
} while (0)
struct intel_engine_cs;
#define I915_NATIVE_BINS 18
extern int i915_native_detail;
u64 i915_render_idle_stamp(struct intel_engine_cs *engine, u64 *stamp);
enum i915_pipe_event {
	PIPE_ADD, PIPE_READY, PIPE_DISPATCH, PIPE_RETIRE, PIPE_ACTIVE,
	PIPE_IDLE, PIPE_WAKE, PIPE_AWAKE, PIPE_PARK, PIPE_SLEEP, PIPE_RESUME,
	PIPE_GUC_SEND, PIPE_SIGNAL, PIPE_EXEC_BEGIN, PIPE_EXEC_END, PIPE_DEREG
};
enum pipe_metric {
	PM_DEPEND, PM_RUNNABLE, PM_SEND, PM_SIGNAL, PM_RETIRE,
	PM_SELECT, PM_VMA, PM_PIN, PM_CREATE, PM_REGISTER, PM_METRICS
};
extern int i915_pipe_enabled;
extern int i915_stage_timing;
void i915_pipe_elapsed(enum pipe_metric, u64);
#define pipe_timed(metric, stmt) do { \
	u64 _start = unlikely(READ_ONCE(i915_pipe_enabled)) && READ_ONCE(i915_stage_timing) ? native_now() : 0; \
	stmt; \
	if (_start) \
		i915_pipe_elapsed((metric), _start); \
} while (0)
extern int i915_prio_fast;
void i915_pipe_event(enum i915_pipe_event event, u64 *token);
#define pipe_record(event, token) do { \
	if (unlikely(READ_ONCE(i915_pipe_enabled))) \
		i915_pipe_event(event, token); \
} while (0)

struct native_interval {
	u64 ns, samples, bins[I915_NATIVE_BINS];
};

struct native_stats {
	u64 queued, ready, dispatched, retired, skipped, guilty;
	struct native_interval dependencies, submission, dispatch_to_signal;
	struct native_interval irq_to_work, work_to_signal, dma_map;
	u64 heartbeat_stalls, rps_queued_ns;
	struct native_interval rps_work;
	struct native_interval wait_sleep, flip_wait, dispatch_retire;
	struct native_interval render_burst, render_idle, ready_idle, kick_work;
	u64 idle_mark, kick_mark;
};

extern struct native_stats i915_native_stats;
extern int i915_native_enabled;
extern int i915_render_irq;
extern struct drm_i915_private *i915_native_device;

static inline void native_sample(struct native_interval *stat, u64 start, u64 end)
{
	if (start && end >= start) {
		atomic_add_64(&stat->ns, end - start);
		atomic_add_64(&stat->samples, 1);
		if (unlikely(READ_ONCE(i915_native_detail))) {
			u64 us = (end - start) / 1000;
			unsigned int bin = us ? 64 - __builtin_clzll(us) : 0;

			if (bin >= I915_NATIVE_BINS)
				bin = I915_NATIVE_BINS - 1;
			atomic_add_64(&stat->bins[bin], 1);
		}
	}
}

static inline bool native_detail_for(struct drm_i915_private *i915)
{
	return unlikely(READ_ONCE(i915_native_detail)) &&
		READ_ONCE(i915_native_enabled) && i915 == READ_ONCE(i915_native_device);
}

void i915_native_irq(struct intel_breadcrumbs *b);
#endif
