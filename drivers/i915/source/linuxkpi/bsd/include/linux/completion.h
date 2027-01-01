/* SPDX-License-Identifier: MIT */
#ifndef DRM_FREEBSD_COMPLETION_H
#define DRM_FREEBSD_COMPLETION_H
#include_next <linux/completion.h>
#ifdef DRM_NATIVE_FREEBSD
/* Keep the shared completion ABI, including wait channel and lock. */
void drm_completion_post(struct completion *, int);
int drm_completion_try(struct completion *);
long drm_completion_wait(struct completion *, int, int, unsigned long);
#undef complete
#undef complete_all
#undef try_wait_for_completion
#undef wait_for_completion
#undef wait_for_completion_interruptible
#undef wait_for_completion_timeout
#undef wait_for_completion_interruptible_timeout
#define complete(c) drm_completion_post((c), 0)
#define complete_all(c) drm_completion_post((c), 1)
#define try_wait_for_completion(c) drm_completion_try(c)
#define wait_for_completion(c) ((int)drm_completion_wait((c), 0, 0, 0))
#define wait_for_completion_interruptible(c) ((int)drm_completion_wait((c), 1, 0, 0))
#define wait_for_completion_timeout(c,t) ((unsigned long)drm_completion_wait((c), 0, 1, (t)))
#define wait_for_completion_interruptible_timeout(c,t) drm_completion_wait((c), 1, 1, (t))
#endif
#endif
