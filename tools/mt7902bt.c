/* SPDX-License-Identifier: BSD-2-Clause
 * FreeBSD ugen bootstrap for the IMC MT7902 Bluetooth function.
 * Protocol references: drivers/mt7902/ng_ubt_mt7902.c and Linux btmtk.c.
 * Does not claim an interface, reset the USB device or touch the PCI WLAN.
 */
#include <dev/usb/usb.h>
#include <dev/usb/usb_ioctl.h>
#include <err.h>
#include <sha256.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/endian.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#include <unistd.h>

#define IMAGE "/boot/firmware/mediatek/BT_RAM_CODE_MT7902_1_1_hdr.bin"
#define DIGEST                                                                 \
	"4f53b5e02fbd933172e18caf952bda410a877eaad00561781528cb4aff58dc38"
static uint8_t image[509320];
static unsigned sections;
static int fd;
static int verbose;

static int control(unsigned type, unsigned request, unsigned value,
		   unsigned index, void *buf, unsigned size)
{
	struct usb_ctl_request x = {0};
	x.ucr_data = buf;
	x.ucr_flags = (type & 128) ? 4 : 0; /* USB_SHORT_XFER_OK */
	x.ucr_request.bmRequestType = type;
	x.ucr_request.bRequest = request;
	le16enc(x.ucr_request.wValue, value);
	le16enc(x.ucr_request.wIndex, index);
	le16enc(x.ucr_request.wLength, size);
	if (ioctl(fd, USB_DO_REQUEST, &x) < 0)
		err(1, "USB request %02x/%02x", type, request);
	if (x.ucr_actlen > size || (!(type & 128) && x.ucr_actlen != size))
		errx(1, "short USB transfer %u/%u", x.ucr_actlen, size);
	return x.ucr_actlen;
}
static uint32_t regread(uint32_t addr)
{
	uint8_t buf[4];
	if (control(0xc0, 0x63, addr >> 16, addr & 65535, buf, 4) != 4)
		errx(1, "chip identification");
	return le32dec(buf);
}
static unsigned wmt(uint8_t op, uint8_t flag, const uint8_t *data, size_t len)
{
	uint8_t packet[258] = {0x6f, 0xfc, 0, 1, op, 0, 0, flag}, event[64];
	if (len > 250)
		errx(1, "oversized WMT packet");
	packet[2] = len + 5;
	le16enc(packet + 5, len + 1);
	memcpy(packet + 8, data, len);
	control(0x20, 0, 0, 0, packet, len + 8);
	/* Activation on cold hardware can take considerably longer than a
	 * section acknowledgement. Never resend FUNC_CTRL while it starts. */
	for (int i = 0; i < (op == 6 ? 500 : 200); i++) {
		if (i)
			usleep(op == 6 ? 10000 : 1000);
		int n = control(0xc0, 1, 48, 0, event, sizeof(event));
		if (!n)
			continue;
		if (verbose && (flag == 0 || flag == 1 || flag == 3)) {
			fprintf(stderr, "WMT op %u phase %u:", op, flag);
			for (int j = 0; j < n; j++)
				fprintf(stderr, " %02x", event[j]);
			fprintf(stderr, "\n");
		}
		if (n < 7 || event[0] != 0xe4 || event[1] + 2 != n ||
		    event[2] != 2 || event[3] != op ||
		    le16dec(event + 4) + 6 != n)
			errx(1, "unexpected WMT event for %u/%u (%d bytes)", op,
			     flag, n);
		return event[6];
	}
	errx(1, "WMT response timeout for %u/%u", op, flag);
}
static void load_image(void)
{
	char digest[65];
	FILE *f = fopen(IMAGE, "rb");
	if (!f)
		err(1, IMAGE);
	if (fread(image, 1, sizeof image, f) != sizeof image ||
	    fgetc(f) != EOF || ferror(f))
		errx(1, "unexpected firmware size");
	fclose(f);
	if (!SHA256_Data(image, sizeof image, digest) || strcmp(digest, DIGEST))
		errx(1, "unrecognized MT7902 firmware");
	sections = le32dec(image + 44);
	if (!sections || sections > 128)
		errx(1, "invalid section count");
	size_t end = 96 + sections * 64;
	for (unsigned i = 0; i < sections; i++) {
		const uint8_t *map = image + 96 + i * 64;
		size_t offset = le32dec(map + 4), size = le32dec(map + 16);
		if (offset < end || offset > sizeof image ||
		    size > sizeof image - offset || size > le32dec(map + 8))
			errx(1, "invalid section %u", i);
		end = offset + size;
	}
}
static void download(void)
{
	for (unsigned i = 0; i < sections; i++) {
		const uint8_t *map = image + 96 + i * 64;
		size_t off = le32dec(map + 4), size = le32dec(map + 16);
		if (!size)
			continue;
		uint8_t desc[53] = {0};
		memcpy(desc + 1, map + 12, 52);
		unsigned status = 1;
		for (unsigned j = 0; j < 20 && status == 1; j++) {
			if (j)
				usleep(100000);
			status = wmt(1, 0, desc, sizeof desc);
		}
		if (status == 2)
			continue;
		if (status != 0)
			errx(1, "section %u rejected (%u)", i, status);
		for (size_t pos = 0; pos < size;) {
			size_t n = size - pos > 250 ? 250 : size - pos;
			int phase = pos == 0 ? 1 : pos + n == size ? 3 : 2;
			status = wmt(1, phase, image + off + pos, n);
			if (status != 0 && status != 2)
				errx(1, "section %u offset %zu status %u", i,
				     pos, status);
			pos += n;
		}
	}
	usleep(100000);
	uint8_t opt[4], enable = 1;
	le32enc(opt, 0x00010001);
	control(0x5e, 2, 0x7401, 0x1890, opt, sizeof opt);
	if (wmt(6, 0, &enable, 1) != 0)
		errx(1, "Bluetooth function enable failed");
	usleep(100000);
}
int main(int argc, char **argv)
{
	char key[64], location[512], path[64];
	size_t n = sizeof location - 1;
	unsigned unit, bus, addr;
	char extra;
	if (argc != 3 || strncmp(argv[2], "ubt", 3) ||
	    strspn(argv[2] + 3, "0123456789") != strlen(argv[2] + 3) ||
	    sscanf(argv[2], "ubt%3u%c", &unit, &extra) != 1 ||
	    (strcmp(argv[1], "--probe") && strcmp(argv[1], "--start") &&
	     strcmp(argv[1], "--verbose")))
		errx(2, "usage: mt7902bt --probe|--start|--verbose ubtN");
	/* Leave other controllers to the normal bluetooth(8) startup path. */
	snprintf(key, sizeof key, "dev.ubt.%u.%%pnpinfo", unit);
	if (sysctlbyname(key, location, &n, NULL, 0) || n == 0 ||
	    n >= sizeof location)
		err(1, "USB identity");
	location[n] = 0;
	if (!strstr(location, "vendor=0x13d3 product=0x3579 "))
		return 0;
	n = sizeof location - 1;
	snprintf(key, sizeof key, "dev.ubt.%u.%%location", unit);
	if (sysctlbyname(key, location, &n, NULL, 0) || n == 0 ||
	    n >= sizeof(location))
		err(1, "controller location");
	location[n] = 0;
	char *p = strstr(location, "ugen=ugen");
	if (!p || sscanf(p, "ugen=ugen%u.%u", &bus, &addr) != 2 || bus > 255 ||
	    addr > 127)
		errx(1, "no USB location");
	snprintf(path, sizeof path, "/dev/ugen%u.%u", bus, addr);
	fd = open(path, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		err(1, "%s", path);
	struct usb_device_descriptor d;
	if (ioctl(fd, USB_GET_DEVICE_DESC, &d) < 0)
		err(1, "USB descriptor");
	if (le16dec(d.idVendor) != 0x13d3 || le16dec(d.idProduct) != 0x3579)
		return 0;
	int lock =
	    open("/var/run/mt7902bt.lock", O_CREAT | O_RDWR | O_NOFOLLOW, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		err(1, "bootstrap lock");
	uint32_t chip = regread(0x70010200), rev = regread(0x80021004);
	if (chip != 0x7902 || (rev & 255) != 0)
		errx(1, "unsupported chip %x revision %x", chip, rev);
	load_image();
	printf("MT7902 Bluetooth %s revision %x firmware %.14s verified\n",
	       path, rev, image);
	if (!strcmp(argv[1], "--probe"))
		return 0;
	verbose = !strcmp(argv[1], "--verbose");
	download();
	puts("MT7902 Bluetooth function enabled");
	return 0;
}
