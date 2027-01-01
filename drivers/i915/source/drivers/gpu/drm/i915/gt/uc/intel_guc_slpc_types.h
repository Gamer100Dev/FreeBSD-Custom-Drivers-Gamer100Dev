/* SPDX-License-Identifier: MIT */
/*
 * Copyright © 2021 Intel Corporation
 */

#ifndef _INTEL_GUC_SLPC_TYPES_H_
#define _INTEL_GUC_SLPC_TYPES_H_

#ifdef __FreeBSD__
#include <sys/taskqueue.h>
#include <sys/callout.h>
#include <sys/lock.h>
#include <sys/mutex.h>
extern struct taskqueue *i915_slpc_queue;
#endif
#include <linux/atomic.h>
#include <linux/workqueue.h>
#include <linux/mutex.h>
#include <linux/types.h>

#define SLPC_RESET_TIMEOUT_MS 5

struct intel_guc_slpc {
	struct i915_vma *vma;
	struct slpc_shared_data *vaddr;
	bool supported;
	bool selected;

	/* Indicates this is a server part */
	bool min_is_rpmax;

	/* platform frequency limits */
	u32 min_freq;
	u32 rp0_freq;
	u32 rp1_freq;
	u32 boost_freq;

	/* frequency softlimits */
	u32 min_freq_softlimit;
	u32 max_freq_softlimit;
	bool ignore_eff_freq;

	/* cached media ratio mode */
	u32 media_ratio_mode;

	/* Protects set/reset of boost freq
	 * and value of num_waiters
	 */
	struct mutex lock;

#ifdef __FreeBSD__
	struct task boost_work;
	struct mtx boost_gate;
	struct callout pulse_end, boost_retry;
	sbintime_t last_render, pulse_start;
	u32 pulse_posts, pulse_late, floor_restores;
	bool pulse_pending;
	u8 restore_retries;
	bool boost_online;
	u32 posted_boost; /* Last temporary minimum sent, zero at policy floor. */
	u32 boost_errors;
#else
	struct work_struct boost_work;
#endif
	atomic_t num_waiters;
	u32 num_boosts;
};

#endif
