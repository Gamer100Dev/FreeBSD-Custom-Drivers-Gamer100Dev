/*-
 * Copyright (c) 2010 Isilon Systems, Inc.
 * Copyright (c) 2010 iX Systems, Inc.
 * Copyright (c) 2010 Panasas, Inc.
 * Copyright (c) 2013-2016 Mellanox Technologies, Ltd.
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 * 1. Redistributions of source code must retain the above copyright
 *    notice unmodified, this list of conditions, and the following
 *    disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * $FreeBSD$
 */

#ifndef	_BSD_LKPI_LINUX_MODULEPARAM_H_
#define	_BSD_LKPI_LINUX_MODULEPARAM_H_

#include <sys/types.h>
#include <sys/sysctl.h>

#include <linux/types.h>

#ifndef LINUXKPI_PARAM_PARENT
#define	LINUXKPI_PARAM_PARENT	_compat_linuxkpi
#endif

#ifndef DRM_PARAM_PARENT
#define	DRM_PARAM_PARENT	_hw
#endif

#ifndef LINUXKPI_PARAM_PREFIX
#define	LINUXKPI_PARAM_PREFIX	/* empty prefix is the default */
#endif

#ifndef LINUXKPI_PARAM_PERM
#define	LINUXKPI_PARAM_PERM(perm) (((perm) & 0222) ? CTLFLAG_RWTUN : CTLFLAG_RDTUN)
#endif

#define	LINUXKPI_PARAM_CONCAT_SUB(a,b,c,d) a##b##c##d
#define	LINUXKPI_PARAM_CONCAT(...) LINUXKPI_PARAM_CONCAT_SUB(__VA_ARGS__)
#define	LINUXKPI_PARAM_PASS(...) __VA_ARGS__
#define	LINUXKPI_PARAM_DESC(name) LINUXKPI_PARAM_CONCAT(linuxkpi_,LINUXKPI_PARAM_PREFIX,name,_desc)
#define	LINUXKPI_PARAM_NAME(name) LINUXKPI_PARAM_CONCAT(LINUXKPI_PARAM_PREFIX,name,,)
#define	DRM_PARAM_NAME LINUXKPI_PARAM_CONCAT(DRM_PARAM_PARENT,DRM_SYSCTL_PARAM_PREFIX,,)

/* No good place to put it (manu 20200522) */
SYSCTL_DECL(_hw_dri);
SYSCTL_DECL(_dev_drm);

#ifdef DRM_NATIVE_FREEBSD
#include <sys/kernel.h>
#include <sys/systm.h>
/* The hw.* OID owns the type, loader value, and storage. Publish a
 * secondary spelling only when the static compatibility namespace is
 * present. No graphics control depends on it. Loader dependencies keep
 * any modular parent alive through SYSUNINIT on mixed stacks. */
struct drm_param_alias {
	struct sysctl_oid *primary, *alias;
	const char *legacy;
};

static inline void
drm_param_attach(void *arg)
{
	struct drm_param_alias *a = arg;
	struct sysctl_oid *oid = a->primary, *p;
	char key[MAXPATHLEN];
	int flags;

	sysctl_wlock();
	SYSCTL_FOREACH(p, SYSCTL_CHILDREN(&sysctl___compat)) {
		if (strcmp(p->oid_name, "linuxkpi") == 0 &&
		    (p->oid_kind & (CTLTYPE | CTLFLAG_DYN)) == CTLTYPE_NODE &&
		    p->oid_handler == NULL)
			break;
	}
	sysctl_wunlock();
	if (!p)
		return;
	flags = oid->oid_kind & ~(CTLFLAG_DORMANT | CTLFLAG_NOFETCH);
	/* Native settings take priority if both spellings were supplied. */
	snprintf(key, sizeof(key), "hw.%s.%s",
	    SYSCTL_PARENT(oid)->oid_name, oid->oid_name);
	if (testenv(key))
		flags |= CTLFLAG_NOFETCH;
	a->alias = sysctl_add_oid(NULL, SYSCTL_CHILDREN(p), OID_AUTO,
	    a->legacy, flags, oid->oid_arg1, oid->oid_arg2, oid->oid_handler,
	    oid->oid_fmt, oid->oid_descr, oid->oid_label);
	if (!a->alias)
		printf("DRM: cannot register compat.linuxkpi.%s\n", a->legacy);
}

static inline void
drm_param_detach(void *arg)
{
	struct drm_param_alias *a = arg;
	if (a->alias) {
		int error = sysctl_remove_oid(a->alias, 1, 0);
		KASSERT(error == 0, ("DRM alias teardown %d", error));
		(void)error;
		a->alias = NULL;
	}
}

#define DRM_LEGACY_PARAM(n) DRM_PARAM_EXPAND(DRM_PARAM_NAME, n, LINUXKPI_PARAM_NAME(n))
#define DRM_PARAM_EXPAND(p,n,alias) DRM_PARAM_PAIR(p,n,alias)
#define DRM_PARAM_PAIR(p,n,key) \
	static struct drm_param_alias drm_cfg_##key = { \
	    &sysctl__##p##_##n, NULL, #key }; \
	SYSINIT(drm_cfg_##key, SI_SUB_KLD, SI_ORDER_ANY, \
	    drm_param_attach, &drm_cfg_##key); \
	SYSUNINIT(drm_cfg_##key, SI_SUB_KLD, SI_ORDER_ANY, \
	    drm_param_detach, &drm_cfg_##key)

#define	LINUXKPI_PARAM_bool(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_BOOL(DRM_PARAM_NAME, OID_AUTO, \
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_byte(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_U8(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_short(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_S16(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_ushort(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_U16(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_int(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_INT(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_uint(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_UINT(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_bint(name, var, perm)				\
	LINUXKPI_PARAM_int(name, var, perm)

#define	LINUXKPI_PARAM_hexint(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_UINT(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_long(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_LONG(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_ulong(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_ULONG(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_llong(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_QUAD(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	LINUXKPI_PARAM_ullong(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_UQUAD(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#define	module_param_string(name, str, len, perm)			\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_STRING(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), (str), (len),\
	LINUXKPI_PARAM_DESC(name))); \
	DRM_LEGACY_PARAM(name)

#else
#define	LINUXKPI_PARAM_bool(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_BOOL(LINUXKPI_PARAM_PARENT, OID_AUTO,\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_BOOL(DRM_PARAM_NAME, OID_AUTO, \
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_byte(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_U8(LINUXKPI_PARAM_PARENT, OID_AUTO,	\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_U8(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_short(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_S16(LINUXKPI_PARAM_PARENT, OID_AUTO,	\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_S16(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_ushort(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_U16(LINUXKPI_PARAM_PARENT, OID_AUTO,	\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_U16(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_int(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_INT(LINUXKPI_PARAM_PARENT, OID_AUTO,	\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_INT(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_uint(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_UINT(LINUXKPI_PARAM_PARENT, OID_AUTO,\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_UINT(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_bint(name, var, perm)				\
	LINUXKPI_PARAM_int(name, var, perm)

#define	LINUXKPI_PARAM_hexint(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_UINT(LINUXKPI_PARAM_PARENT, OID_AUTO,\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_UINT(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_long(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_LONG(LINUXKPI_PARAM_PARENT, OID_AUTO,\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_LONG(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_ulong(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_ULONG(LINUXKPI_PARAM_PARENT, OID_AUTO,\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_ULONG(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_llong(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_QUAD(LINUXKPI_PARAM_PARENT, OID_AUTO,\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_QUAD(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	LINUXKPI_PARAM_ullong(name, var, perm)				\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_UQUAD(LINUXKPI_PARAM_PARENT, OID_AUTO,\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_UQUAD(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), &(var), 0,\
	LINUXKPI_PARAM_DESC(name)))

#define	module_param_string(name, str, len, perm)			\
	extern const char LINUXKPI_PARAM_DESC(name)[];			\
	LINUXKPI_PARAM_PASS(SYSCTL_STRING(LINUXKPI_PARAM_PARENT, OID_AUTO,\
	LINUXKPI_PARAM_NAME(name), LINUXKPI_PARAM_PERM(perm), (str), (len),\
	LINUXKPI_PARAM_DESC(name)));					\
	LINUXKPI_PARAM_PASS(SYSCTL_STRING(DRM_PARAM_NAME, OID_AUTO,	\
	name, LINUXKPI_PARAM_PERM(perm), (str), (len),\
	LINUXKPI_PARAM_DESC(name)))

#endif
#define	module_param_named(name, var, type, mode)	\
	LINUXKPI_PARAM_##type(name, var, mode)

#define	module_param(var, type, mode)	\
	LINUXKPI_PARAM_##type(var, var, mode)

#define	module_param_named_unsafe(name, var, type, mode) \
	LINUXKPI_PARAM_##type(name, var, mode)

#define	module_param_unsafe(var, type, mode) \
	LINUXKPI_PARAM_##type(var, var, mode)

#define	module_param_array(var, type, addr_argc, mode)

#define	MODULE_PARM_DESC(name, desc) \
	const char LINUXKPI_PARAM_DESC(name)[] = { desc }

#define	kernel_param_lock(...) do {} while (0)
#define	kernel_param_unlock(...) do {} while (0)

SYSCTL_DECL(_compat_linuxkpi);

#endif	/* _BSD_LKPI_LINUX_MODULEPARAM_H_ */
