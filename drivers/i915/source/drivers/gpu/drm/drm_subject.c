/* SPDX-License-Identifier: MIT */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <sys/proc.h>
#include <sys/stack.h>
#include <sys/sysctl.h>
#include <drm/drm_subject.h>

SYSCTL_DECL(_hw_dri);
static int warn_stack;
int drm_check_readers;
SYSCTL_INT(_hw_dri, OID_AUTO, drm_warn_stack, CTLFLAG_RWTUN,
    &warn_stack, 0, "Print kernel stack on graphics warnings");
SYSCTL_INT(_hw_dri, OID_AUTO, drm_check_readers, CTLFLAG_RWTUN,
    &drm_check_readers, 0, "Check graphics RCU access assertions");

void
drm_fault_stack(void)
{
	struct stack st;

	stack_save(&st);
	stack_print(&st);
}

void
drm_fault_warn(const char *expr, const char *path, int line)
{
	printf("DRM warning %s at %s:%d\n", expr, path, line);
	if (warn_stack)
		drm_fault_stack();
}

/* Never carry a thread name or credential pointer outside PROC_LOCK.
 * The i915 context records a TID. DRM files may also record a PID. */
pid_t
drm_subject(pid_t id, char *name, size_t n, uid_t *uid)
{
	struct proc *p;
	struct thread *td;
	pid_t result;

	if (id > PID_MAX) {
		td = tdfind(id, -1);
		if (!td)
			return -1;
		p = td->td_proc;
		strlcpy(name, td->td_name, n);
		result = td->td_tid;
	} else {
		p = pfind(id);
		if (!p)
			return -1;
		strlcpy(name, p->p_comm, n);
		result = p->p_pid;
	}
	if (uid)
		*uid = p->p_ucred->cr_uid;
	PROC_UNLOCK(p);
	return result;
}
