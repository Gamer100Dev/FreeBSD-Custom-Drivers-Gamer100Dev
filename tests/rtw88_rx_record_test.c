/* SPDX-License-Identifier: BSD-2-Clause */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../drivers/rtw88/native/rtw88_native_rx_record.h"

int
main(void)
{
	uint8_t batch[197] = {0};
	struct rtw88_rx_record r;
	size_t pos = 0;

	/* Unknown rate, unsupported PHY size, short MPDU, C2H, then a frame. */
	le32enc(batch, 8);
	batch[12] = 0x7f;
	le32enc(batch + 32, (1U << 16) | 8);
	le32enc(batch + 72, 4);
	/* C2H has a shift and non-frame metadata, and starts at byte 104. */
	le32enc(batch + 104, (1U << 24) | (1U << 16) |
	    RTW88_NATIVE_RX_DESC_W0_PHYST | 2);
	le32enc(batch + 112, RTW88_NATIVE_RX_DESC_W2_C2H);
	batch[116] = 0x7f;
	batch[137] = 0x42;
	batch[138] = 0x09;
	/* Final record ends without alignment padding. */
	le32enc(batch + 144, 29);
	batch[168] = 0x08; /* 802.11 data frame. */
	batch[156] = 0x53;
	assert(rtw88_rx_record_decode(batch, sizeof(batch), &r) ==
	    RTW88_RX_BAD_RATE);
	pos += r.next;
	assert(pos == 32);
	assert(rtw88_rx_record_decode(batch + pos, sizeof(batch) - pos, &r) ==
	    RTW88_RX_BAD_DRVINFO);
	pos += r.next;
	assert(pos == 72);
	assert(rtw88_rx_record_decode(batch + pos, sizeof(batch) - pos, &r) ==
	    RTW88_RX_SHORT);
	pos += r.next;
	assert(pos == 104);
	assert(rtw88_rx_record_decode(batch + pos, sizeof(batch) - pos, &r) ==
	    RTW88_RX_C2H);
	assert(r.payload_len == 2 && batch[pos + r.payload_offset] == 0x42);
	assert(batch[pos + r.payload_offset + 1] == 9);
	pos += r.next;
	assert(pos == 144);
	assert(rtw88_rx_record_decode(batch + pos, sizeof(batch) - pos, &r) ==
	    RTW88_RX_FRAME);
	assert(r.rate == 0x53 && r.next == 53 && pos + r.next == sizeof(batch));

	assert(rtw88_rx_record_decode(batch + pos, 52, &r) ==
	    RTW88_RX_TRUNCATED && !r.next);
	assert(rtw88_rx_record_decode(batch + 104, 32, &r) ==
	    RTW88_RX_TRUNCATED && !r.next);
	le32enc(batch + 104, 1);
	assert(rtw88_rx_record_decode(batch + 104, 25, &r) ==
	    RTW88_RX_SHORT && r.next == 25);
	memset(batch, 0, sizeof(batch));
	assert(rtw88_rx_record_decode(batch, sizeof(batch), &r) ==
	    RTW88_RX_END && !r.next);
	assert(rtw88_rx_record_decode(batch, 3, &r) == RTW88_RX_END && !r.next);
	assert(rtw88_rx_record_decode(batch, 23, &r) ==
	    RTW88_RX_TRUNCATED && !r.next);
	le32enc(batch + 8, RTW88_NATIVE_RX_DESC_W2_C2H);
	assert(rtw88_rx_record_decode(batch, 24, &r) ==
	    RTW88_RX_TRUNCATED && !r.next);
	puts("RTL8822BU mixed USB records, C2H, truncation and padding passed");
	return (0);
}
