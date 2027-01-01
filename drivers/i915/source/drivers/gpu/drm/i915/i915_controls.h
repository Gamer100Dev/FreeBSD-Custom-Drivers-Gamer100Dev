/* SPDX-License-Identifier: MIT */
#ifndef I915_CONTROLS_H
#define I915_CONTROLS_H
struct kobject;
struct attribute;
struct kobject *i915_control_dir(struct kobject *, const char *);
int i915_control_attach(struct kobject *, struct kobject *, const char *);
int i915_control_attr(struct kobject *, const struct attribute *);
int i915_control_attrs(struct kobject *, const struct attribute * const *);
void i915_control_detach(struct kobject *);
void i915_control_free(struct kobject *);
#endif
