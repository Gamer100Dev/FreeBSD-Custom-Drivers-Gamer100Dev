/* SPDX-License-Identifier: MIT */
#ifndef DRM_LOADER_MODE_H
#define DRM_LOADER_MODE_H
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kenv.h>

/* The caller owns a kern_getenv result. Never look up a truncated key. */
static inline char *
drm_loader_mode(const char *connector)
{
	char key[KENV_MNAMELEN + 1], *mode = NULL;
	int len;

	if (connector && *connector) {
		len = snprintf(key, sizeof(key), "kern.vt.fb.modes.%s", connector);
		if (len > 0 && (size_t)len < sizeof(key))
			mode = kern_getenv(key);
		if (bootverbose)
			printf("[drm] %s mode for %s\n",
			    mode ? "connector" : "checking default", connector);
	}
	return mode ? mode : kern_getenv("kern.vt.fb.default_mode");
}
#endif
