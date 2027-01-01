/* SPDX-License-Identifier: MIT */
/* Private engine/GT controls. A directory is owned by its registration
 * site, never by a global kset. Retain the embedded attribute context for
 * upstream show/store callbacks. Registration and teardown are serialized
 * by device attach/detach. Remove children before their parent. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/sysctl.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include "i915_controls.h"

static MALLOC_DEFINE(M_INTELCTL, "intelctl", "Intel graphics controls");

static ssize_t
control_read(struct kobject *ctx, struct attribute *attr, char *out)
{
	struct kobj_attribute *a = container_of(attr, struct kobj_attribute, attr);

	return a->show ? a->show(ctx, a, out) : -EIO;
}

static ssize_t
control_write(struct kobject *ctx, struct attribute *attr, const char *in,
    size_t len)
{
	struct kobj_attribute *a = container_of(attr, struct kobj_attribute, attr);

	return a->store ? a->store(ctx, a, in, len) : -EIO;
}

/* GT power attribute groups still share the upstream registration API. */
static const struct sysfs_ops power_ops = {
	.show = control_read, .store = control_write
};
static const struct kobj_type power_type = { .sysfs_ops = &power_ops };

int
i915_control_attach(struct kobject *ctx, struct kobject *parent, const char *name)
{
	if (!parent || !parent->oidp)
		return -ENODEV;
	ctx->parent = parent;
	ctx->ktype = &power_type;
	ctx->name = strdup(name, M_INTELCTL);
	ctx->oidp = SYSCTL_ADD_NODE(NULL, SYSCTL_CHILDREN(parent->oidp),
	    OID_AUTO, name, CTLFLAG_RD | CTLFLAG_MPSAFE, NULL, name);
	if (!ctx->oidp) {
		free(ctx->name, M_INTELCTL);
		ctx->name = NULL;
		return -ENOMEM;
	}
	return 0;
}

struct kobject *
i915_control_dir(struct kobject *parent, const char *name)
{
	struct kobject *ctx = malloc(sizeof(*ctx), M_INTELCTL, M_WAITOK | M_ZERO);

	if (i915_control_attach(ctx, parent, name)) {
		free(ctx, M_INTELCTL);
		return NULL;
	}
	return ctx;
}

int
i915_control_attr(struct kobject *ctx, const struct attribute *attr)
{
	int access = CTLTYPE_STRING | CTLFLAG_MPSAFE;

	if (!ctx || !ctx->oidp)
		return -ENODEV;
	if (attr->mode & 0444)
		access |= CTLFLAG_RD;
	if (attr->mode & 0222)
		access |= CTLFLAG_WR;
	return sysctl_add_oid(NULL, SYSCTL_CHILDREN(ctx->oidp), OID_AUTO,
	    attr->name, access, ctx, (uintptr_t)attr, sysctl_handle_attr, "A",
	    attr->name, NULL) ? 0 : -ENOMEM;
}

int
i915_control_attrs(struct kobject *ctx, const struct attribute * const *attrs)
{
	int error;

	for (; *attrs; attrs++) {
		error = i915_control_attr(ctx, *attrs);
		if (error)
			return error;
	}
	return 0;
}

void
i915_control_detach(struct kobject *ctx)
{
	int error;

	if (!ctx || !ctx->oidp)
		return;
	error = sysctl_remove_oid(ctx->oidp, 1, 1);
	KASSERT(error == 0, ("i915 sysctl removal failed %d", error));
	if (error) {
		printf("i915 cannot remove %s (%d)\n", ctx->name, error);
		return;
	}
	ctx->oidp = NULL;
	free(ctx->name, M_INTELCTL);
	ctx->name = NULL;
	ctx->parent = NULL;
}

void
i915_control_free(struct kobject *ctx)
{
	if (ctx) {
		i915_control_detach(ctx);
		if (!ctx->oidp)
			free(ctx, M_INTELCTL);
	}
}
