/* SPDX-License-Identifier: MIT */
#ifndef DRM_PANEL_ID_H
#define DRM_PANEL_ID_H

#include <linux/dmi.h>

#ifdef DRM_NATIVE_FREEBSD
const char *drm_panel_identity(enum dmi_field);
bool drm_panel_equals(enum dmi_field, const char *);
const struct dmi_system_id *drm_panel_find(const struct dmi_system_id *);
int drm_panel_apply(const struct dmi_system_id *);
#else
#define drm_panel_identity dmi_get_system_info
#define drm_panel_equals dmi_match
#define drm_panel_find dmi_first_match
#define drm_panel_apply dmi_check_system
#endif
#endif
