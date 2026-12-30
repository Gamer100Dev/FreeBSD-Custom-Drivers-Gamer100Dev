/* SPDX-License-Identifier: MIT */
#ifndef DRM_DISPLAY_DUMP_H
#define DRM_DISPLAY_DUMP_H
#include <sys/param.h>
#include <sys/systm.h>

/* Assemble a complete row before printing to avoid interleaving the
 * individual octets of EDID, MST and CRTC diagnostics across CPUs. */
static inline void
drm_display_dump(const char *level, const char *label, const void *buf, size_t n)
{
	static const char digits[] = "0123456789abcdef";
	const uint8_t *p = buf;
	char line[16 * 3 + 1];

	while (n) {
		char *q = line;
		size_t count = n < 16 ? n : 16;

		n -= count;
		while (count--) {
			uint8_t v = *p++;
			*q++ = ' ';
			*q++ = digits[v >> 4];
			*q++ = digits[v & 15];
		}
		*q = 0;
		printf("%s %s%s\n", level, label, line);
	}
}
#endif
