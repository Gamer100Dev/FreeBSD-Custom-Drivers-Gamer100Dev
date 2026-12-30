/* SPDX-License-Identifier: MIT */
#ifndef DRM_CTA_H
#define DRM_CTA_H

#include <linux/hdmi.h>

#ifdef DRM_NATIVE_FREEBSD
void drm_cta_avi_init(struct hdmi_avi_infoframe *);
int drm_cta_spd_init(struct hdmi_spd_infoframe *, const char *, const char *);
int drm_cta_vendor_init(struct hdmi_vendor_infoframe *);
int drm_cta_hdr_init(struct hdmi_drm_infoframe *);
int drm_cta_avi_check(const struct hdmi_avi_infoframe *);
int drm_cta_spd_check(const struct hdmi_spd_infoframe *);
int drm_cta_hdr_check(const struct hdmi_drm_infoframe *);
int drm_cta_vendor_check(struct hdmi_vendor_infoframe *);
int drm_cta_hdr_read(struct hdmi_drm_infoframe *, const void *, size_t);
int drm_cta_hdr_write(const struct hdmi_drm_infoframe *, void *, size_t);
ssize_t drm_cta_pack(union hdmi_infoframe *, void *, size_t);
ssize_t drm_cta_encode(const union hdmi_infoframe *, void *, size_t);
int drm_cta_decode(union hdmi_infoframe *, const void *, size_t);
void drm_cta_log(const char *, struct device *, const union hdmi_infoframe *);
#else
#define drm_cta_avi_init hdmi_avi_infoframe_init
#define drm_cta_spd_init hdmi_spd_infoframe_init
#define drm_cta_vendor_init hdmi_vendor_infoframe_init
#define drm_cta_hdr_init hdmi_drm_infoframe_init
#define drm_cta_avi_check hdmi_avi_infoframe_check
#define drm_cta_spd_check hdmi_spd_infoframe_check
#define drm_cta_hdr_check hdmi_drm_infoframe_check
#define drm_cta_vendor_check hdmi_vendor_infoframe_check
#define drm_cta_hdr_read hdmi_drm_infoframe_unpack_only
#define drm_cta_pack hdmi_infoframe_pack
#define drm_cta_encode hdmi_infoframe_pack_only
#define drm_cta_decode hdmi_infoframe_unpack
#define drm_cta_log hdmi_infoframe_log
#endif
#endif
