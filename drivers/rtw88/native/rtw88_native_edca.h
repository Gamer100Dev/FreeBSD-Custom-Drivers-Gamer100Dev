/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _RTW88_NATIVE_EDCA_H_
#define _RTW88_NATIVE_EDCA_H_

/* RTL8822B EDCA bits 31:27 are outside the four WME fields. */
static inline uint32_t
rtw88_edca_value(uint32_t old, const struct wmeParams *p, unsigned int slot,
    unsigned int sifs)
{
	unsigned int aifs = MIN(255U, p->wmep_aifsn * slot + sifs);

	return ((old & 0xf8000000U) |
	    ((uint32_t)p->wmep_txopLimit << 16) |
	    ((uint32_t)(p->wmep_logcwmax & 15) << 12) |
	    ((uint32_t)(p->wmep_logcwmin & 15) << 8) | aifs);
}
#endif
