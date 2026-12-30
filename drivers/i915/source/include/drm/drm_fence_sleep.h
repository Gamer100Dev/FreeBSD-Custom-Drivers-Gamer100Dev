/*-
 * Copyright (c) 2022 Beckhoff Automation GmbH & Co. KG
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS ``AS IS'' AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED. IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 *
 */

/* Common private wait channel for DRM and DMA-BUF. */
#ifndef DRM_NATIVE_FENCE_SLEEP_H
#define DRM_NATIVE_FENCE_SLEEP_H
#include <sys/sleepqueue.h>
static inline long
drm_fence_sleep(volatile u_int *done, bool intr, long timeout)
{
	const void *channel = __DEVOLATILE(void *, done);
	const bool timed = timeout != MAX_SCHEDULE_TIMEOUT;
	const u_long start = ticksl;
	long left = timeout;
	int error;

	for (;;) {
		sleepq_lock(channel);
		if (timed) {
			u_long elapsed = ticksl - start;
			left = elapsed >= (u_long)timeout ? 0 : timeout - elapsed;
		}
		if (atomic_load_acq_int(done) || left == 0) {
			sleepq_release(channel);
			return (left);
		}
		sleepq_add(channel, NULL, "dmafence", SLEEPQ_SLEEP |
		    (intr ? SLEEPQ_INTERRUPTIBLE : 0), 0);
		error = 0;
		if (timed) {
			sleepq_set_timeout(channel, MIN(left, INT_MAX));
			error = intr ? sleepq_timedwait_sig(channel, 0) :
			    sleepq_timedwait(channel, 0);
		} else if (intr)
			error = sleepq_wait_sig(channel, 0);
		else
			sleepq_wait(channel, 0);

		if (error && error != EWOULDBLOCK) {
			/* Preserve the native errno for a Linux ioctl caller. */
			if (curthread->td_lkpi_task != NULL)
				linux_schedule_save_interrupt_value(
				    curthread->td_lkpi_task, -error);
			return (-ERESTARTSYS);
		}
	}
}
#endif
