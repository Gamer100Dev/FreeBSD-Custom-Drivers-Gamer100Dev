/* SPDX-License-Identifier: MIT */
#ifndef DRM_NATIVE_THREAD_H
#define DRM_NATIVE_THREAD_H
#include <sys/param.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/signalvar.h>

static inline bool
drm_thread_interrupted(void)
{
	struct thread *td = curthread;
	struct proc *p = td->td_proc;
	bool pending;

	PROC_LOCK(p);
	pending = SIGPENDING(td);
	PROC_UNLOCK(p);
	return pending;
}

static inline bool
drm_thread_exiting(bool killed)
{
	struct thread *td = curthread;
	struct proc *p = td->td_proc;
	bool exiting;

	/* The caller owns its thread. No PID lookup or task allocation. */
	PROC_LOCK(p);
	exiting = (p->p_flag & P_WEXIT) && (!killed ||
	    SIGISMEMBER(td->td_siglist, SIGKILL) ||
	    SIGISMEMBER(p->p_siglist, SIGKILL));
	PROC_UNLOCK(p);
	return exiting;
}
#endif
