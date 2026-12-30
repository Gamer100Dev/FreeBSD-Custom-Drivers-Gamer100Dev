/* SPDX-License-Identifier: MIT */
#ifndef DRM_FIRMWARE_IMAGE_H
#define DRM_FIRMWARE_IMAGE_H
#ifdef __FreeBSD__
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/malloc.h>
#pragma push_macro("firmware")
#undef firmware
#include <sys/firmware.h>
typedef struct firmware drm_fw_image;
#pragma pop_macro("firmware")
#include <linux/device.h>

#define drm_image_size(image) ((image)->datasize)
#define drm_image_data(image) ((const uint8_t *)(image)->data)

/* Reference the firmware registry entry itself throughout parsing. Preserve
 * the platform's filename, basename and progressively flattened aliases.
 */
static inline int
drm_image_get(const drm_fw_image **out, const char *path, struct device *dev,
    bool warn)
{
	const char *base, *separator;
	const drm_fw_image *image;

	if (!out)
		return -EINVAL;
	*out = NULL;
	if (!dev || !path)
		return -EINVAL;
	image = firmware_get_flags(path, FIRMWARE_GET_NOWARN);
	base = strrchr(path, '/');
	if (!image && base && base[1])
		image = firmware_get_flags(base + 1, FIRMWARE_GET_NOWARN);
	if (!image && (base || strchr(path, '.') || strchr(path, '-'))) {
		char *key = strdup(path, M_TEMP);

		for (separator = "/.-"; !image && *separator; separator++) {
			bool changed = false;

			for (char *p = key; *p; p++)
				if (*p == *separator) {
					*p = '_';
					changed = true;
				}
			if (changed)
				image = firmware_get_flags(key, FIRMWARE_GET_NOWARN);
		}
		free(key, M_TEMP);
	}
	if (!image && warn)
		device_printf(dev->bsddev, "missing firmware %s\n", path);
	*out = image;
	return image ? 0 : -ENOENT;
}

static inline void drm_image_put(const drm_fw_image *image)
{
	if (image)
		firmware_put(image, FIRMWARE_UNLOAD);
}
#else
#include <linux/firmware.h>
typedef struct firmware drm_fw_image;
#define drm_image_size(image) ((image)->size)
#define drm_image_data(image) ((image)->data)
#define drm_image_get(out, path, dev, warn) ((warn) ? request_firmware(out, path, dev) : firmware_request_nowarn(out, path, dev))
#define drm_image_put release_firmware
#endif
#endif
