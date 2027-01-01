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

#include <sys/cdefs.h>
__FBSDID("$FreeBSD$");

#include <sys/param.h>
#include <sys/module.h>

MODULE_VERSION(dmabuf, 1);
MODULE_DEPEND(dmabuf, fbreclaim, 1, 1, 1);

/* Per-thread native dispatch state shared by DRM, TTM and fence waits.
 * Only ioctl entry may allocate. No user pointer or caller frame is
 * retained in a cached slot on return. */
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/proc.h>
#include <sys/osd.h>
#include <drm/drm_call.h>

static MALLOC_DEFINE(M_DRMCALL, "drmcall", "Graphics call state");
static unsigned call_slot;

static void
drop_call(void *ptr)
{
	free(ptr, M_DRMCALL);
}

static void
start_calls(void *arg)
{
	call_slot = osd_thread_register(drop_call);
}

static void
stop_calls(void *arg)
{
	osd_thread_deregister(call_slot);
	call_slot = 0;
}
SYSINIT(drm_call, SI_SUB_DRIVERS, SI_ORDER_FIRST, start_calls, NULL);
SYSUNINIT(drm_call, SI_SUB_DRIVERS, SI_ORDER_FIRST, stop_calls, NULL);

struct drm_call *
drm_call_state(bool create)
{
	struct drm_call *state;

	if (!call_slot)
		return NULL;
	state = osd_thread_get(curthread, call_slot);
	if (state || !create)
		return state;
	state = malloc(sizeof(*state), M_DRMCALL, M_WAITOK | M_ZERO);
	if (osd_thread_set_reserved(curthread, call_slot, osd_reserve(call_slot),
	    state)) {
		drop_call(state);
		return NULL;
	}
	return state;
}

void
drm_call_interrupted(int error)
{
	struct drm_call *state = drm_call_state(false);

	if (state && state->active)
		state->interrupt = error;
}
