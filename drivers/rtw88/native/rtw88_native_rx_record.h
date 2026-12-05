/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _RTW88_NATIVE_RX_RECORD_H_
#define _RTW88_NATIVE_RX_RECORD_H_

#include <sys/types.h>
#include <sys/endian.h>

#define RTW88_NATIVE_RX_DESC_SIZE		24U
#define RTW88_NATIVE_RX_C2H_HEADER_SIZE	2U
#define RTW88_NATIVE_RX_DESC_W0_PKT_LEN	0x00003fffU
#define RTW88_NATIVE_RX_DESC_W0_DRVINFO	0x000f0000U
#define RTW88_NATIVE_RX_DESC_W0_SHIFT	0x03000000U
#define RTW88_NATIVE_RX_DESC_W0_CRCERR	(1U << 14)
#define RTW88_NATIVE_RX_DESC_W0_ICVERR	(1U << 15)
#define RTW88_NATIVE_RX_DESC_W0_ENC_TYPE	0x00700000U
#define RTW88_NATIVE_RX_DESC_W0_PHYST	(1U << 26)
#define RTW88_NATIVE_RX_DESC_W0_SWDEC	(1U << 27)
#define RTW88_NATIVE_RX_DESC_W2_C2H		(1U << 28)
#define RTW88_NATIVE_RX_FCS_LEN		4U
#define RTW88_NATIVE_RX_MAX_FRAME		11454U
#define RTW88_NATIVE_RX_PHY_STATUS_SIZE	32U
#define RTW88_NATIVE_RX_RATE_MAX		0x54U

enum rtw88_rx_kind {
	RTW88_RX_END, RTW88_RX_TRUNCATED, RTW88_RX_BAD_RATE,
	RTW88_RX_BAD_DRVINFO, RTW88_RX_SHORT, RTW88_RX_C2H, RTW88_RX_FRAME
};

struct rtw88_rx_record {
	size_t next;
	size_t payload_offset;
	size_t payload_len;
	uint32_t w0;
	uint8_t shift;
	uint8_t driver_info;
	uint8_t rate;
};

/* A bounded record can be skipped even when its radio metadata is bad. */
static inline enum rtw88_rx_kind
rtw88_rx_record_decode(const uint8_t *desc, size_t remaining,
    struct rtw88_rx_record *r)
{
	uint32_t w2;
	size_t end, padded;

	r->next = 0;
	if (remaining < RTW88_NATIVE_RX_DESC_SIZE)
		return (remaining <= 3 ? RTW88_RX_END : RTW88_RX_TRUNCATED);
	r->w0 = le32dec(desc);
	w2 = le32dec(desc + 8);
	if (r->w0 == 0 && w2 == 0)
		return (RTW88_RX_END);
	r->payload_len = r->w0 & RTW88_NATIVE_RX_DESC_W0_PKT_LEN;
	r->driver_info = ((r->w0 & RTW88_NATIVE_RX_DESC_W0_DRVINFO) >> 16) * 8;
	r->shift = (r->w0 & RTW88_NATIVE_RX_DESC_W0_SHIFT) >> 24;
	r->payload_offset = RTW88_NATIVE_RX_DESC_SIZE + r->shift + r->driver_info;
	if (r->payload_len == 0 || r->payload_offset > remaining ||
	    r->payload_len > remaining - r->payload_offset)
		return (RTW88_RX_TRUNCATED);

	end = r->payload_offset + r->payload_len;
	padded = (end + 7) & ~(size_t)7;
	/* The last record can arrive without all its alignment padding. */
	r->next = padded < remaining ? padded : remaining;
	if (w2 & RTW88_NATIVE_RX_DESC_W2_C2H)
		return (r->payload_len < RTW88_NATIVE_RX_C2H_HEADER_SIZE ?
		    RTW88_RX_SHORT : RTW88_RX_C2H);
	r->rate = desc[12] & 0x7f;
	if (r->rate >= RTW88_NATIVE_RX_RATE_MAX)
		return (RTW88_RX_BAD_RATE);
	if ((r->driver_info != 0 || (r->w0 & RTW88_NATIVE_RX_DESC_W0_PHYST)) &&
	    r->driver_info != RTW88_NATIVE_RX_PHY_STATUS_SIZE)
		return (RTW88_RX_BAD_DRVINFO);
	return (r->payload_len <= RTW88_NATIVE_RX_FCS_LEN ?
	    RTW88_RX_SHORT : RTW88_RX_FRAME);
}

#endif
