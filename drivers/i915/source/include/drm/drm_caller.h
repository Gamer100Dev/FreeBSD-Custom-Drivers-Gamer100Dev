/* SPDX-License-Identifier: MIT */
#ifndef DRM_CALLER_H
#define DRM_CALLER_H
/* Diagnostics consume the executing thread's name and numeric ID only.
 * Never use these borrowed fields to retain a task or to identify its
 * process. Signal and wakeup users still require full task state. */
#ifdef __FreeBSD__
#include <sys/proc.h>
#define DRM_CALLER_NAME (curthread->td_name)
#define DRM_CALLER_TID (curthread->td_tid)
#else
#define DRM_CALLER_NAME (current->comm)
#define DRM_CALLER_TID task_pid_nr(current)
#endif
#endif
