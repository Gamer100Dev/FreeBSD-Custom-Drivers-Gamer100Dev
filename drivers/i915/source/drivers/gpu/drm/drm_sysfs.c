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

#include <drm/drm_heap.h>
#include <linux/device.h>
#include <linux/err.h>

#include <drm/drm_accel.h>
#include <drm/drm_connector.h>
#include <drm/drm_device.h>
#include <drm/drm_print.h>
#include <drm/drm_property.h>
#include <drm/drm_sysfs.h>

#include "drm_internal.h"
#include "drm_crtc_internal.h"

#define to_drm_connector(d) dev_get_drvdata(d)

static struct device_type drm_sysfs_device_minor = {
	.name = "drm_minor"
};

static struct device_type drm_sysfs_device_connector = {
	.name = "drm_connector",
};

struct class *drm_class;

static char *drm_devnode(struct device *dev, umode_t *mode)
{
	char *drm_name = NULL;

	if (asprintf(&drm_name, M_DRMHEAP, "dri/%s", dev_name(dev)) < 0)
		drm_name = NULL;
	return drm_name;
}

/* Share the dynamic sys.class namespace through FreeBSD OID references.
 * The bus owns the devclass. DRM owns its child controls until unload. */
static struct sysctl_ctx_list class_ctx;
static struct class graphics_class;

int drm_sysfs_init(void)
{
	struct class *c = &graphics_class;
	struct sysctl_oid *root, *classes;

	c->name = "drm";
	c->bsdclass = devclass_create(c->name);
	if (!c->bsdclass)
		return -ENOMEM;
	sysctl_ctx_init(&class_ctx);
	root = SYSCTL_ADD_ROOT_NODE(&class_ctx, OID_AUTO, "sys",
	    CTLFLAG_RD | CTLFLAG_MPSAFE, NULL, "sys");
	if (!root)
		goto fail;
	classes = SYSCTL_ADD_NODE(&class_ctx, SYSCTL_CHILDREN(root), OID_AUTO,
	    "class", CTLFLAG_RD | CTLFLAG_MPSAFE, NULL, "class");
	if (!classes)
		goto fail;
	kobject_init(&c->kobj, NULL);
	c->kobj.name = "drm";
	c->kobj.oidp = SYSCTL_ADD_NODE(&class_ctx, SYSCTL_CHILDREN(classes),
	    OID_AUTO, c->name, CTLFLAG_RD | CTLFLAG_MPSAFE, NULL, "drm");
	if (!c->kobj.oidp)
		goto fail;
	c->devnode = drm_devnode;
	drm_class = c;
	return 0;
fail:
	sysctl_ctx_free(&class_ctx);
	return -ENOMEM;
}

void drm_sysfs_destroy(void)
{
	if (!drm_class)
		return;
	if (sysctl_ctx_free(&class_ctx)) {
		printf("DRM class still has active controls\n");
		return;
	}
	graphics_class.kobj.oidp = NULL;
	drm_class = NULL;
}

void drm_sysfs_hotplug_event(struct drm_device *dev)
{
	struct sbuf *sb = sbuf_new_auto();

	drm_dbg_kms(dev, "generating hotplug event\n");

	sbuf_printf(sb, "cdev=dri/%s", dev_name(dev->primary->kdev));
	sbuf_finish(sb);
	devctl_notify("DRM", "CONNECTOR", "HOTPLUG", sbuf_data(sb));
	sbuf_delete(sb);
}

void drm_sysfs_connector_hotplug_event(struct drm_connector *connector)
{
	struct drm_device *dev = connector->dev;
	struct sbuf *sb = sbuf_new_auto();

	drm_dbg_kms(connector->dev,
		    "[CONNECTOR:%d:%s] generating connector hotplug event\n",
		    connector->base.id, connector->name);

	sbuf_printf(sb, "cdev=dri/%s connector=%u",
	    dev_name(dev->primary->kdev), connector->base.id);
	sbuf_finish(sb);
	devctl_notify("DRM", "CONNECTOR", "HOTPLUG", sbuf_data(sb));
	sbuf_delete(sb);
}

void drm_sysfs_connector_property_event(struct drm_connector *connector,
					struct drm_property *property)
{
	struct drm_device *dev = connector->dev;
	struct sbuf *sb = sbuf_new_auto();

	drm_dbg_kms(connector->dev,
		    "[CONNECTOR:%d:%s] generating connector property event for [PROP:%d:%s]\n",
		    connector->base.id, connector->name,
		    property->base.id, property->name);

	sbuf_printf(sb, "cdev=dri/%s connector=%u property=%u",
	    dev_name(dev->primary->kdev), connector->base.id, property->base.id);
	sbuf_finish(sb);
	devctl_notify("DRM", "CONNECTOR", "HOTPLUG", sbuf_data(sb));
	sbuf_delete(sb);
}

static void drm_sysfs_release(struct device *dev)
{
	kfree(dev);
}

/*
 * Connector properties
 */
static ssize_t status_store(struct device *device,
			   struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct drm_connector *connector = to_drm_connector(device);
	struct drm_device *dev = connector->dev;
	enum drm_connector_force old_force;
	int ret;

	ret = mutex_lock_interruptible(&dev->mode_config.mutex);
	if (ret)
		return ret;

	old_force = connector->force;

	if (sysfs_streq(buf, "detect"))
		connector->force = 0;
	else if (sysfs_streq(buf, "on"))
		connector->force = DRM_FORCE_ON;
	else if (sysfs_streq(buf, "on-digital"))
		connector->force = DRM_FORCE_ON_DIGITAL;
	else if (sysfs_streq(buf, "off"))
		connector->force = DRM_FORCE_OFF;
	else
		ret = -EINVAL;

	if (old_force != connector->force || !connector->force) {
		drm_dbg_kms(dev, "[CONNECTOR:%d:%s] force updated from %d to %d or reprobing\n",
			    connector->base.id, connector->name,
			    old_force, connector->force);

		connector->funcs->fill_modes(connector,
					     dev->mode_config.max_width,
					     dev->mode_config.max_height);
	}

	mutex_unlock(&dev->mode_config.mutex);

	return ret ? ret : count;
}

static ssize_t status_show(struct device *device,
			   struct device_attribute *attr,
			   char *buf)
{
	struct drm_connector *connector = to_drm_connector(device);
	enum drm_connector_status status;

	status = READ_ONCE(connector->status);

	return sysfs_emit(buf, "%s\n",
			  drm_get_connector_status_name(status));
}

static ssize_t dpms_show(struct device *device,
			   struct device_attribute *attr,
			   char *buf)
{
	struct drm_connector *connector = to_drm_connector(device);
	int dpms;

	dpms = READ_ONCE(connector->dpms);

	return sysfs_emit(buf, "%s\n", drm_get_dpms_name(dpms));
}

static ssize_t enabled_show(struct device *device,
			    struct device_attribute *attr,
			   char *buf)
{
	struct drm_connector *connector = to_drm_connector(device);
	bool enabled;

	enabled = READ_ONCE(connector->encoder);

	return sysfs_emit(buf, enabled ? "enabled\n" : "disabled\n");
}

static ssize_t edid_show(struct file *filp, struct kobject *kobj,
			 struct bin_attribute *attr, char *buf, loff_t off,
			 size_t count)
{
	struct device *connector_dev = kobj_to_dev(kobj);
	struct drm_connector *connector = to_drm_connector(connector_dev);
	ssize_t ret;

	ret = drm_edid_connector_property_show(connector, buf, off, count);

	return ret;
}

static ssize_t modes_show(struct device *device,
			   struct device_attribute *attr,
			   char *buf)
{
	struct drm_connector *connector = to_drm_connector(device);
	struct drm_display_mode *mode;
	int written = 0;

	mutex_lock(&connector->dev->mode_config.mutex);
	list_for_each_entry(mode, &connector->modes, head) {
		written += scnprintf(buf + written, PAGE_SIZE - written, "%s\n",
				    mode->name);
	}
	mutex_unlock(&connector->dev->mode_config.mutex);

	return written;
}

static ssize_t connector_id_show(struct device *device,
				 struct device_attribute *attr,
				 char *buf)
{
	struct drm_connector *connector = to_drm_connector(device);

	return sysfs_emit(buf, "%d\n", connector->base.id);
}

static DEVICE_ATTR_RW(status);
static DEVICE_ATTR_RO(enabled);
static DEVICE_ATTR_RO(dpms);
static DEVICE_ATTR_RO(modes);
static DEVICE_ATTR_RO(connector_id);

static struct attribute *connector_dev_attrs[] = {
	&dev_attr_status.attr,
	&dev_attr_enabled.attr,
	&dev_attr_dpms.attr,
	&dev_attr_modes.attr,
	&dev_attr_connector_id.attr,
	NULL
};

static struct bin_attribute edid_attr = {
	.attr.name = "edid",
	.attr.mode = 0444,
	.size = 0,
	.read = edid_show,
};

static struct bin_attribute *connector_bin_attrs[] = {
	&edid_attr,
	NULL
};

static const struct attribute_group connector_dev_group = {
	.attrs = connector_dev_attrs,
	.bin_attrs = connector_bin_attrs,
};

static const struct attribute_group *connector_dev_groups[] = {
	&connector_dev_group,
	NULL
};

/* DRM child attributes retain the public device_attribute callback ABI.
 * Their storage is released only after the parent sysctl subtree drains. */
static ssize_t
drm_attr_read(struct kobject *obj, struct attribute *attr, char *out)
{
	struct device_attribute *a = container_of(attr, struct device_attribute, attr);

	if (!a->show)
		return -EIO;
	return a->show(container_of(obj, struct device, kobj), a, out);
}

static ssize_t
drm_attr_write(struct kobject *obj, struct attribute *attr, const char *in,
    size_t len)
{
	struct device_attribute *a = container_of(attr, struct device_attribute, attr);

	if (!a->store)
		return -EIO;
	return a->store(container_of(obj, struct device, kobj), a, in, len);
}

/* FreeBSD device references are shared with the parent bus. Follow the
 * release order of sys/compat/linuxkpi/common/src/linux_kobject.c, including
 * foreign ksets. Never touch node storage after calling its owner. */
static void
drm_drop_reference(struct kobject *obj)
{
	struct kset *set;
	char *name;

	if (!refcount_release((volatile u_int *)&obj->kref.refcount))
		return;
	if (obj->oidp)
		sysctl_remove_oid(obj->oidp, 1, 1);
	set = obj->kset;
	if (set) {
		/* External membership retains the same mutex and critical
		 * section as the parent. Final release runs outside both. */
		mtx_lock(&set->list_lock);
		sched_pin();
		list_del_init(&obj->entry);
		sched_unpin();
		mtx_unlock(&set->list_lock);
		drm_drop_reference(&set->kobj);
	}
	name = obj->name;
	if (obj->ktype && obj->ktype->release)
		obj->ktype->release(obj);
	if (name)
		drm_release_batch(name);
}

void
drm_node_drop(struct device *node)
{
	if (node)
		drm_drop_reference(&node->kobj);
}

static void
drm_node_release(struct kobject *obj)
{
	struct device *node = container_of(obj, struct device, kobj);

	if (node->release)
		node->release(node);
	else if (node->class && node->class->dev_release)
		node->class->dev_release(node);
}

static const struct sysfs_ops drm_node_ops = {
	.show = drm_attr_read, .store = drm_attr_write
};
static const struct kobj_type drm_node_type = {
	.sysfs_ops = &drm_node_ops, .release = drm_node_release
};

/* A class unit can predate DRM registration. Never take the softc from
 * a different driver and never delete a borrowed newbus child. */
static int
drm_node_attach(struct device *node, bool initialize_resources)
{
	device_t child = node->bsddev;
	device_t parent = node->parent ? node->parent->bsddev : NULL;
	int unit = node->devt ? MINOR(node->devt) : (parent ? -1 : 0);
	bool created = false;
	int error = 0;

	kobject_init(&node->kobj, &drm_node_type);
	if (initialize_resources) {
		spin_lock_init(&node->devres_lock);
		INIT_LIST_HEAD(&node->devres_head);
	}
	if (child) {
		node->bsddev_attached_here = false;
		return 0;
	}
	bus_topo_lock();
	if (unit >= 0)
		child = devclass_get_device(node->class->bsdclass, unit);
	if (!child && parent) {
		child = device_add_child(parent, node->class->kobj.name, unit);
		created = child != NULL;
	}
	if (!child)
		error = -ENODEV;
	else if (!created && device_get_softc(child) &&
	    device_get_softc(child) != node)
		error = -EBUSY;
	else {
		node->bsddev = child;
		node->bsddev_attached_here = created;
		device_set_softc(child, node);
	}
	bus_topo_unlock();
	return error;
}

void
drm_node_disconnect(struct device *node)
{
	device_t child = node->bsddev;

	if (!child)
		return;
	bus_topo_lock();
	if (device_get_softc(child) == node)
		device_set_softc(child, NULL);
	if (node->bsddev_attached_here) {
		int error = device_delete_child(device_get_parent(child), child);
		if (error)
			printf("DRM child deletion failed (%d)\n", error);
	}
	node->bsddev_attached_here = false;
	node->bsddev = NULL;
	bus_topo_unlock();
}

/* Private DRM nodes already own a formatted name. Register that name
 * once without reinterpreting it as a printf format. The existing device
 * release path removes the subtree and frees its M_DRMHEAP name. */
static int
publish_groups(struct device *node, const struct attribute_group **groups)
{
	struct kobject *obj = &node->kobj;

	if (!node->bsddev || !node->class || !node->class->kobj.oidp ||
	    !obj->name || obj->oidp)
		return -ENODEV;
	if (!node->devt)
		node->devt = makedev(0, device_get_unit(node->bsddev));
	obj->parent = &node->class->kobj;
	obj->oidp = SYSCTL_ADD_NODE(NULL, SYSCTL_CHILDREN(obj->parent->oidp),
	    OID_AUTO, obj->name, CTLFLAG_RD | CTLFLAG_MPSAFE, NULL, obj->name);
	if (!obj->oidp)
		return -ENOMEM;
	return sysfs_create_groups(obj, groups);
}

int
drm_node_publish(struct device *node)
{
	return publish_groups(node, node->groups);
}

int drm_sysfs_connector_add(struct drm_connector *connector)
{
	struct drm_device *dev = connector->dev;
	int rv;

	if (connector->kdev)
		return 0;

	struct device *node;
	char *name;

	if (asprintf(&name, M_DRMHEAP, "card%d-%s", dev->primary->index,
	    connector->name) < 0)
		return -ENOMEM;
	for (char *c = name; *c; c++)
		if (*c == '/')
			*c = '!';
	node = malloc(sizeof(*node), M_DRMHEAP, M_WAITOK | M_ZERO);
	node->class = drm_class;
	node->parent = dev->primary->kdev;
	node->groups = connector_dev_groups;
	node->release = drm_sysfs_release;
	node->type = &drm_sysfs_device_connector;
	rv = drm_node_attach(node, true);
	node->kobj.name = name;
	if (rv) {
		drm_node_drop(node);
		return rv;
	}
	dev_set_drvdata(node, connector);
	rv = drm_node_publish(node);
	if (rv) {
		drm_node_disconnect(node);
		drm_node_drop(node);
		return rv;
	}
	connector->kdev = node;
	return 0;
}

int drm_sysfs_connector_add_late(struct drm_connector *connector)
{
	return 0;
}

void drm_sysfs_connector_remove_early(struct drm_connector *connector)
{
}

void drm_sysfs_connector_remove(struct drm_connector *connector)
{
	if (connector->kdev == NULL)
		return;

	drm_node_disconnect(connector->kdev);
	drm_node_drop(connector->kdev);
	connector->kdev = NULL;
}

struct device *drm_sysfs_minor_alloc(struct drm_minor *minor)
{
	const char *minor_str;
	struct device *kdev;
	int rv;

	kdev = kzalloc(sizeof(*kdev), GFP_KERNEL);
	if (kdev == NULL)
		return ERR_PTR(-ENOMEM);

#ifdef __linux__
	device_initialize(kdev);
#endif

	if (minor->type == DRM_MINOR_ACCEL) {
		minor_str = "accel%d";
		accel_set_device_instance_params(kdev, minor->index);
	} else {
		if (minor->type == DRM_MINOR_RENDER)
			minor_str = "renderD%d";
		else
			minor_str = "card%d";

		kdev->devt = MKDEV(DRM_MAJOR, minor->index);
		kdev->class = drm_class;
		kdev->type = &drm_sysfs_device_minor;
	}

	kdev->parent = minor->dev->dev;
	kdev->release = drm_sysfs_release;
#ifdef __FreeBSD__
	/* FreeBSD depends on kdev->devt initialized already */
	rv = drm_node_attach(kdev, true);
	if (rv)
		goto err;
#endif
	dev_set_drvdata(kdev, minor);

	if (asprintf(&kdev->kobj.name, M_DRMHEAP, minor_str, minor->index) < 0) {
		kdev->kobj.name = NULL;
		rv = -ENOMEM;
		goto err;
	}

	rv = drm_dev_alias(kdev, minor, minor_str);
	if (rv < 0)
		goto err;
	return kdev;

err:
	drm_node_disconnect(kdev);
	drm_node_drop(kdev);
	return ERR_PTR(rv);
}

int drm_class_device_register(struct device *dev)
{
	if (IS_ERR_OR_NULL(drm_class))
		return (-ENOENT);

	int error;
	bool borrowed = dev->bsddev != NULL;

	dev->class = drm_class;
	error = drm_node_attach(dev, false);
	if (error)
		return error;
	error = publish_groups(dev, dev->class->dev_groups);
	if (error && !borrowed)
		drm_node_disconnect(dev);
	return error;
}

void drm_class_device_unregister(struct device *dev)
{
	sysfs_remove_groups(&dev->kobj, dev->class->dev_groups);
	drm_node_disconnect(dev);
	drm_node_drop(dev);
}
