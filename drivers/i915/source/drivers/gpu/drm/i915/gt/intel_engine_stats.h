/* SPDX-License-Identifier: MIT */
/*
 * Copyright © 2020 Intel Corporation
 */

#ifndef __INTEL_ENGINE_STATS_H__
#define __INTEL_ENGINE_STATS_H__

#include <linux/atomic.h>
#include <linux/ktime.h>
#include <linux/seqlock.h>

#include "i915_gem.h" /* GEM_BUG_ON */
#include "intel_engine.h"
#ifdef __FreeBSD__
#include "i915_native.h"
#endif
#include "intel_rps_types.h"

static inline void intel_engine_context_in(struct intel_engine_cs *engine)
{
	struct intel_engine_execlists_stats *stats = &engine->stats.execlists;
#ifdef __linux__
	unsigned long flags;
#endif

	if (stats->active) {
		stats->active++;
		return;
	}

	/* The writer is serialised; but the pmu reader may be from hardirq */
#ifdef __linux__
	local_irq_save(flags);
#elif defined(__FreeBSD__)
	preempt_disable();
#endif
	write_seqcount_begin(&stats->lock);

	stats->start = intel_rps_clock();
	stats->active++;

	write_seqcount_end(&stats->lock);
#ifdef __FreeBSD__
	if (unlikely(READ_ONCE(i915_pipe_enabled)) && engine->id == RCS0 &&
	    engine->i915 == READ_ONCE(i915_native_device))
		i915_pipe_event(PIPE_ACTIVE, NULL);
	if (engine->id == RCS0 && READ_ONCE(i915_native_stats.idle_mark) &&
	    engine->i915 == READ_ONCE(i915_native_device)) {
		u64 last = atomic_readandclear_64(&i915_native_stats.idle_mark);

		if (native_detail_for(engine->i915))
			native_sample(&i915_native_stats.render_idle, last, ktime_to_ns(stats->start));
	}
#endif
#ifdef __linux__
	local_irq_restore(flags);
#elif defined(__FreeBSD__)
	preempt_enable();
#endif

	GEM_BUG_ON(!stats->active);
}

static inline void intel_engine_context_out(struct intel_engine_cs *engine)
{
	struct intel_engine_execlists_stats *stats = &engine->stats.execlists;
	ktime_t end;
#ifdef __linux__
	unsigned long flags;
#endif

	GEM_BUG_ON(!stats->active);
	if (stats->active > 1) {
		stats->active--;
		return;
	}

#ifdef __linux__
	local_irq_save(flags);
#elif defined(__FreeBSD__)
	preempt_disable();
#endif
	write_seqcount_begin(&stats->lock);

	stats->active--;
	end = intel_rps_clock();
	stats->total = ktime_add(stats->total, ktime_sub(end, stats->start));

	write_seqcount_end(&stats->lock);
#ifdef __FreeBSD__
	if (unlikely(READ_ONCE(i915_pipe_enabled)) && engine->id == RCS0 &&
	    engine->i915 == READ_ONCE(i915_native_device))
		i915_pipe_event(PIPE_IDLE, NULL);
	if (engine->id == RCS0 && native_detail_for(engine->i915)) {
		atomic_store_rel_64(&i915_native_stats.idle_mark, ktime_to_ns(end));
		native_sample(&i915_native_stats.render_burst,
			      ktime_to_ns(stats->start), ktime_to_ns(end));
	}
#endif
#ifdef __linux__
	local_irq_restore(flags);
#elif defined(__FreeBSD__)
	preempt_enable();
#endif
}

#endif /* __INTEL_ENGINE_STATS_H__ */
