/* SPDX-License-Identifier: MIT */
/* Included once by i915_driver.c. Physical ADL-P RCS0 only. */
static struct mtx pipe_mtx;
MTX_SYSINIT(i915_pipe, &pipe_mtx, "i915 pipeline", MTX_SPIN);
int i915_pipe_enabled;
static u64 pipe_epoch;

enum { UNKNOWN, BUSY, READY, DISPATCHED, PENDING, EMPTY, NSTATES };
static const char * const pipe_names[] = {
	"idle_unknown", "busy", "idle_ready_work", "idle_dispatched",
	"idle_pending_dependencies", "idle_no_work"
};

struct pipe_data {
	u64 start, last, since, elapsed[NSTATES], bins[NSTATES][18];
	u64 integral[3], depth_ns[9], idle_wake, idle_wait, zero_ready;
	u64 wake_start, wake_ns, wake_count, first_dispatch, first_active;
	u64 dispatch_ns, dispatch_count, active_ns, active_count;
	u64 state_changes, errors;
	unsigned int count[3], peak, waits, state;
	bool known, busy, guc;
	u64 execs, exec_ns, exec_active;
	u64 dereg, sample_ns[PM_METRICS], samples[PM_METRICS];
	u64 latency[PM_METRICS][18];
	u64 enrolled, runnable, dispatched, retired, sends, signals;
};
static struct pipe_data pipeline;

static void pipe_sample(struct pipe_data *p, enum pipe_metric metric, u64 elapsed)
{
	u64 us = elapsed / 1000;
	unsigned int b = us ? 64 - __builtin_clzll(us) : 0;

	p->latency[metric][b < 18 ? b : 17]++;
	p->sample_ns[metric] += elapsed;
	p->samples[metric]++;
}

void i915_pipe_elapsed(enum pipe_metric metric, u64 start)
{
	u64 end = native_now();

	mtx_lock_spin(&pipe_mtx);
	if (i915_pipe_enabled && start >= pipeline.start && end >= start)
		pipe_sample(&pipeline, metric, end - start);
	mtx_unlock_spin(&pipe_mtx);
}

static void pipe_tick(struct pipe_data *p, u64 now)
{
	u64 dt = now - p->last;
	unsigned int i, depth = 0;

	p->last = now;
	if (p->exec_active)
		p->exec_ns += dt;
	p->elapsed[p->state] += dt;
	for (i = 0; i < 3; i++) {
		depth += p->count[i];
		p->integral[i] += dt * p->count[i];
	}
	p->depth_ns[depth < 8 ? depth : 8] += dt;
	if (!p->count[1])
		p->zero_ready += dt;
	if (p->guc || (p->known && !p->busy)) {
		if (p->wake_start)
			p->idle_wake += dt;
		if (p->waits)
			p->idle_wait += dt;
	}
}

void i915_pipe_event(enum i915_pipe_event event, u64 *token)
{
	struct pipe_data *p = &pipeline;
	u64 now, us;
	unsigned int old, next, bin, depth;

	if (!READ_ONCE(i915_pipe_enabled))
		return;
	mtx_lock_spin(&pipe_mtx);
	if (!i915_pipe_enabled || (token && event != PIPE_ADD &&
	    event != PIPE_SLEEP && event != PIPE_EXEC_BEGIN && (*token >> 2) != pipe_epoch))
		goto out;
	now = native_now();
	pipe_tick(p, now);
	switch (event) {
	case PIPE_EXEC_BEGIN:
		*token = pipe_epoch << 2;
		p->exec_active++;
		p->execs++;
		break;
	case PIPE_EXEC_END:
		if (p->exec_active)
			p->exec_active--;
		break;
	case PIPE_DEREG:
		p->dereg++;
		break;
	case PIPE_SIGNAL:
		if ((*token & 3) == 2)
			pipe_sample(p, PM_SIGNAL, now - token[1]);
		p->signals++;
		break;
	case PIPE_GUC_SEND:
		if ((*token & 3) == 2)
			pipe_sample(p, PM_SEND, now - token[1]);
		p->sends++;
		break;
	case PIPE_ADD:
		p->enrolled++;
		token[1] = now;
		*token = pipe_epoch << 2;
		p->count[0]++;
		break;
	case PIPE_READY:
	case PIPE_DISPATCH:
	case PIPE_RETIRE:
		old = *token & 3;
		if (event == PIPE_DISPATCH && old == 2)
			break; /* replay */
		if (old >= 3 || !p->count[old] ||
		    (event == PIPE_READY && old != 0) ||
		    (event == PIPE_DISPATCH && old != 1)) {
			p->errors++;
			break;
		}
		if (event == PIPE_READY)
			pipe_sample(p, PM_DEPEND, now - token[1]);
		else if (event == PIPE_DISPATCH)
			pipe_sample(p, PM_RUNNABLE, now - token[1]);
		else if (old == 2)
			pipe_sample(p, PM_RETIRE, now - token[1]);
		token[1] = now;
		p->runnable += event == PIPE_READY;
		p->dispatched += event == PIPE_DISPATCH;
		p->retired += event == PIPE_RETIRE;
		p->count[old]--;
		if (event == PIPE_RETIRE)
			*token = 0;
		else {
			p->count[old + 1]++;
			(*token)++;
		}
		if (event == PIPE_DISPATCH && p->first_dispatch) {
			p->dispatch_ns += now - p->first_dispatch;
			p->dispatch_count++;
			p->first_dispatch = 0;
		}
		break;
	case PIPE_ACTIVE:
	case PIPE_IDLE:
		if (p->guc)
			break;
		p->known = true;
		p->busy = event == PIPE_ACTIVE;
		if (p->busy && p->first_active) {
			p->active_ns += now - p->first_active;
			p->active_count++;
			p->first_active = 0;
		}
		break;
	case PIPE_WAKE:
		p->wake_start = p->first_dispatch = p->first_active = now;
		break;
	case PIPE_AWAKE:
		if (p->wake_start) {
			p->wake_ns += now - p->wake_start;
			p->wake_count++;
			p->wake_start = 0;
		}
		break;
	case PIPE_PARK:
		p->first_dispatch = p->first_active = 0;
		break;
	case PIPE_SLEEP:
		*token = pipe_epoch << 2;
		p->waits++;
		break;
	case PIPE_RESUME:
		if (p->waits)
			p->waits--;
		break;
	}
	depth = p->count[0] + p->count[1] + p->count[2];
	if (depth > p->peak)
		p->peak = depth;
	next = !p->known && !p->guc ? UNKNOWN : p->busy ? BUSY :
	    p->count[1] ? READY : p->count[2] ? DISPATCHED :
	    p->count[0] ? PENDING : EMPTY;
	if (next != p->state) {
		us = (now - p->since) / 1000;
		bin = us ? 64 - __builtin_clzll(us) : 0;
		p->bins[p->state][bin < 18 ? bin : 17]++;
		p->state_changes++;
		p->state = next;
		p->since = now;
	}
out:
	mtx_unlock_spin(&pipe_mtx);
}

static bool pipe_supported(struct intel_gt *gt)
{
	return gt->submission_method == INTEL_SUBMISSION_ELSP ||
	    (gt->submission_method == INTEL_SUBMISSION_GUC &&
	     intel_guc_is_ready(&gt->uc.guc));
}

static int pipe_control(SYSCTL_HANDLER_ARGS)
{
	bool guc = false;
	int enable = READ_ONCE(i915_pipe_enabled);
	int err = sysctl_handle_int(oidp, &enable, 0, req);

	if (err || !req->newptr)
		return err;
	if (enable != 0 && enable != 1)
		return EINVAL;
	if (enable) {
		sx_slock(&native_lock);
		if (!i915_native_device ||
		    !pipe_supported(to_gt(i915_native_device))) {
			sx_sunlock(&native_lock);
			return EOPNOTSUPP;
		}
		guc = to_gt(i915_native_device)->submission_method == INTEL_SUBMISSION_GUC;
		sx_sunlock(&native_lock);
	}
	mtx_lock_spin(&pipe_mtx);
	if (enable != i915_pipe_enabled) {
		if (enable) {
			bzero(&pipeline, sizeof(pipeline));
			pipeline.guc = guc;
			pipeline.state = guc ? EMPTY : UNKNOWN;
			pipeline.start = pipeline.since = pipeline.last = native_now();
			pipe_epoch++;
		} else
			pipe_tick(&pipeline, native_now());
		WRITE_ONCE(i915_pipe_enabled, enable);
	}
	mtx_unlock_spin(&pipe_mtx);
	return 0;
}

static int pipe_read(SYSCTL_HANDLER_ARGS)
{
	static const char * const metric[PM_METRICS] = {
		"dependencies", "ready_dispatch", "dispatch_send",
		"dispatch_signal", "dispatch_retire", "context_lookup",
		"vma_lookup", "engine_pin", "request_create", "register_attempt"
	};
	struct pipe_data *p;
	struct sbuf *s = sbuf_new_auto();
	unsigned int i, j;
	u64 epoch;
	int error;

	if (!s)
		return ENOMEM;
	p = kmalloc(sizeof(*p), GFP_KERNEL);
	if (!p) {
		sbuf_delete(s);
		return ENOMEM;
	}
	mtx_lock_spin(&pipe_mtx);
	*p = pipeline;
	epoch = pipe_epoch;
	if (i915_pipe_enabled)
		pipe_tick(p, native_now());
	mtx_unlock_spin(&pipe_mtx);
	sbuf_printf(s, "generation=%ju window_ns=%ju peak=%u transitions=%ju errors=%ju\n",
	    (uintmax_t)epoch, (uintmax_t)(p->last - p->start), p->peak,
	    (uintmax_t)p->state_changes, (uintmax_t)p->errors);
	for (i = 0; i < NSTATES; i++) {
		const char *name = pipe_names[i];

		if (p->guc && i < READY)
			continue;
		if (p->guc)
			name += sizeof("idle_") - 1;
		sbuf_printf(s, "%s_%s_ns=%ju hist_%s=", p->guc ? "host" : "engine",
		    name, (uintmax_t)p->elapsed[i], name);
		for (j = 0; j < 18; j++)
			sbuf_printf(s, "%s%ju", j ? "," : "", (uintmax_t)p->bins[i][j]);
		sbuf_printf(s, "\n");
	}
	for (i = 0; i < PM_METRICS; i++) {
		sbuf_printf(s, "%s_ns=%ju %s_count=%ju hist_%s=", metric[i],
		    (uintmax_t)p->sample_ns[i], metric[i],
		    (uintmax_t)p->samples[i], metric[i]);
		for (j = 0; j < 18; j++)
			sbuf_printf(s, "%s%ju", j ? "," : "", (uintmax_t)p->latency[i][j]);
		sbuf_printf(s, "\n");
	}
#define PIPE_VAL(name, value) sbuf_printf(s, name "=%ju ", (uintmax_t)(value))
	PIPE_VAL("guc_host", p->guc);
	PIPE_VAL("exec_calls", p->execs);
	PIPE_VAL("exec_overlap_ns", p->exec_ns);
	PIPE_VAL("enrolled", p->enrolled);
	PIPE_VAL("runnable", p->runnable);
	PIPE_VAL("dispatched", p->dispatched);
	PIPE_VAL("retired", p->retired);
	PIPE_VAL("breadcrumb_signals", p->signals);
	PIPE_VAL("pending_now", p->count[0]);
	PIPE_VAL("ready_now", p->count[1]);
	PIPE_VAL("dispatched_now", p->count[2]);
	if (p->guc) {
		PIPE_VAL("deregister_done", p->dereg);
		PIPE_VAL("guc_submit_events", p->sends);
		PIPE_VAL("host_wakeup_ns", p->idle_wake);
		PIPE_VAL("host_wait_ns", p->idle_wait);
	} else {
		PIPE_VAL("engine_idle_wakeup_ns", p->idle_wake);
		PIPE_VAL("engine_idle_fence_wait_ns", p->idle_wait);
	}
	PIPE_VAL("zero_ready_ns", p->zero_ready);
	PIPE_VAL("pending_request_ns", p->integral[0]);
	PIPE_VAL("ready_request_ns", p->integral[1]);
	PIPE_VAL("dispatched_request_ns", p->integral[2]);
	PIPE_VAL("wake_ns", p->wake_ns);
	PIPE_VAL("wake_count", p->wake_count);
	PIPE_VAL("wake_dispatch_ns", p->dispatch_ns);
	PIPE_VAL("wake_dispatch_count", p->dispatch_count);
	PIPE_VAL("wake_active_ns", p->active_ns);
	PIPE_VAL("wake_active_count", p->active_count);
#undef PIPE_VAL
	for (i = 0; i < 9; i++)
		sbuf_printf(s, "depth%u_ns=%ju ", i, (uintmax_t)p->depth_ns[i]);
	sbuf_printf(s, "\n");
	error = sbuf_finish(s);
	if (!error)
		error = SYSCTL_OUT(req, sbuf_data(s), sbuf_len(s) + 1);
	sbuf_delete(s);
	kfree(p);
	return error;
}

SYSCTL_PROC(_hw_dri, OID_AUTO, i915_pipeline_enabled, CTLTYPE_INT | CTLFLAG_RW |
    CTLFLAG_MPSAFE, NULL, 0, pipe_control, "I", "Start or freeze RCS0 accounting");
SYSCTL_PROC(_hw_dri, OID_AUTO, i915_pipeline, CTLTYPE_STRING | CTLFLAG_RD |
    CTLFLAG_MPSAFE, NULL, 0, pipe_read, "A", "RCS0 queue occupancy");
