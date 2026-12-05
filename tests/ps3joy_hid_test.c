/* Compile on FreeBSD with cc tests/ps3joy_hid_test.c -lusbhid. */
#include <sys/types.h>
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <usbhid.h>
#include "../drivers/ps3joy/ps3_report.h"

int
main(void)
{
	unsigned char desc[sizeof(ps3_uhid_report_desc)], report[49] = {1};
	const unsigned int axis_usage[] = {0x30, 0x31, 0x32, 0x35, 0x33, 0x34};
	const unsigned int axis_byte[] = {6, 7, 8, 9, 18, 19};
	report_desc_t rd;
	hid_item_t item;
	unsigned int i;

	memcpy(desc, ps3_uhid_report_desc, sizeof(desc));
	rd = hid_use_report_desc(desc, sizeof(desc));
	assert(rd != NULL);
	assert(hid_report_size(rd, hid_input, 1) == sizeof(report));
	assert(hid_report_size(rd, hid_output, 1) == sizeof(report));
	for (i = 0; i < 6; i++) {
		report[axis_byte[i]] = 151 + i;
		assert(hid_locate(rd, 0x10000 | axis_usage[i], hid_input, &item, 1));
		assert(hid_get_data(report, &item) == 151 + (int)i);
	}
	for (i = 0; i < 17; i++) {
		report[2 + i / 8] = 1U << (i % 8);
		assert(hid_locate(rd, 0x90001 + i, hid_input, &item, 1));
		assert(hid_get_data(report, &item) == 1);
		report[2 + i / 8] = 0;
		assert(hid_get_data(report, &item) == 0);
	}
	hid_dispose_report_desc(rd);
	puts("PS3 USB report size, six axes and 17 buttons passed");
	return (0);
}
