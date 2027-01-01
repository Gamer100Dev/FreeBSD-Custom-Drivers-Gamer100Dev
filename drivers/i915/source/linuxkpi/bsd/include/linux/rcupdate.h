/* SPDX-License-Identifier: MIT */
#ifndef DRM_BSD_RCU_DIAGNOSTICS
#define DRM_BSD_RCU_DIAGNOSTICS
#include_next <linux/rcupdate.h>
#ifdef DRM_USE_JOBS
extern int drm_check_readers;
#undef RCU_WARN_ONCE
#define RCU_WARN_ONCE(condition, ...) do { \
	if (__predict_false(drm_check_readers > 0)) \
		WARN_ONCE((condition), ##__VA_ARGS__); \
} while (0)
#endif
#ifdef DRM_NATIVE_FREEBSD
#include <sys/malloc.h>
#include "../../../../reclaim/fbreclaim.h"

CTASSERT(sizeof(struct rcu_head) == 2 * sizeof(void *));
CTASSERT(LINUX_KFREE_RCU_OFFSET_MAX == 4096);
#undef rcu_read_lock
#undef rcu_read_unlock
#undef rcu_read_lock_held
#undef synchronize_rcu
#undef synchronize_rcu_expedited
#undef rcu_barrier
#undef call_rcu
#define rcu_read_lock() fb_read_enter()
#define rcu_read_unlock() fb_read_exit()
#define rcu_read_lock_held() fb_read_held()
#define synchronize_rcu() fb_grace_wait()
#define synchronize_rcu_expedited() fb_grace_wait()
#define rcu_barrier() fb_grace_drain()
#define call_rcu(ptr,func) fb_retire((ptr), (func))
#endif
#endif
