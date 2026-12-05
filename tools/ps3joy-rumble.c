/* cc -Wall -Wextra -o ps3joy-rumble tools/ps3joy-rumble.c */
#include <sys/types.h>
#include <sys/ioctl.h>
#include <dev/usb/usb_ioctl.h>
#include <err.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <dev/usb/usbhid.h>

int
main(int argc, char **argv)
{
	struct usb_device_info info;
	struct usb_gen_descriptor report;
	uint8_t effects[49] = {1, 0, 40, 1, 40, 128};
	int fd;

	if (argc != 2)
		errx(1, "usage: ps3joy-rumble /dev/uhidN");
	if ((fd = open(argv[1], O_WRONLY)) < 0)
		err(1, "%s", argv[1]);
	if (ioctl(fd, USB_GET_DEVICEINFO, &info) < 0)
		err(1, "USB_GET_DEVICEINFO");
	if (info.udi_vendorNo != 0x054c || info.udi_productNo != 0x0268)
		errx(1, "expected a wired Sony 054c:0268");
	memset(&report, 0, sizeof(report));
	report.ugd_data = effects;
	report.ugd_maxlen = sizeof(effects);
	report.ugd_report_type = UHID_OUTPUT_REPORT;
	if (ioctl(fd, USB_SET_REPORT, &report) < 0)
		err(1, "start rumble");
	usleep(350000);
	effects[3] = effects[5] = 0;
	if (ioctl(fd, USB_SET_REPORT, &report) < 0)
		err(1, "stop rumble");
	close(fd);
	return (0);
}
