#include <sys/param.h>
#include <sys/module.h>
#include <sys/kernel.h>
#include <sys/systm.h>
#include <sys/bus.h>
#include <sys/conf.h>
#include <sys/malloc.h>
#include <sys/mutex.h>
#include <sys/fcntl.h>

struct usb_ctl_request;

#include <dev/hid/hid.h>

#include <dev/usb/usb.h>
#include <dev/usb/usbdi.h>
#include <dev/usb/usbdi_util.h>
#include <dev/usb/usbhid.h>
#include <dev/usb/usb_generic.h>
#include <dev/usb/usb_ioctl.h>

#include <dev/evdev/evdev.h>
#include <dev/evdev/input.h>

#define PS3_VENDOR_ID        0x054c
#define PS3_PRODUCT_ID       0x0268
#define PS3_INTERFACE        0
#define PS3_INTR_IN          0x81

#define PS3_REPORT_SIZE      64
#define PS3_REPORT_LENGTH    49
#define PS3_MIN_REPORT_LEN   22

#define PS3_XFER_IN          0
#define PS3_XFER_OUT         1
#define PS3_XFER_COUNT       2

#define PS3_RPT_ID           0x01

#define PS3_BUTTONS_1        2
#define PS3_BUTTONS_2        3
#define PS3_BUTTONS_3        4

#define PS3_LEFT_X           6
#define PS3_LEFT_Y           7
#define PS3_RIGHT_X          8
#define PS3_RIGHT_Y          9

#define PS3_L2_OFFSET        18
#define PS3_R2_OFFSET        19

#define PS3_BTN_SELECT       0x01
#define PS3_BTN_L3           0x02
#define PS3_BTN_R3           0x04
#define PS3_BTN_START        0x08
#define PS3_BTN_UP           0x10
#define PS3_BTN_RIGHT        0x20
#define PS3_BTN_DOWN         0x40
#define PS3_BTN_LEFT         0x80

#define PS3_BTN_L2           0x01
#define PS3_BTN_R2           0x02
#define PS3_BTN_L1           0x04
#define PS3_BTN_R1           0x08
#define PS3_BTN_TRIANGLE     0x10
#define PS3_BTN_CIRCLE       0x20
#define PS3_BTN_CROSS        0x40
#define PS3_BTN_SQUARE       0x80

#define PS3_BTN_PS           0x01

#define PS3_UHID_FIFO_COUNT  50

struct ps3_softc {
	device_t sc_dev;
	struct usb_device *sc_udev;
	struct usb_xfer *sc_xfer[PS3_XFER_COUNT];
	struct evdev_dev *sc_evdev;

	struct usb_fifo_sc sc_fifo;
	struct mtx sc_mtx;

	uint8_t sc_last_report[PS3_REPORT_LENGTH];

	int sc_have_prev;
	bool sc_detaching;

	uint16_t sc_uhid_isize;
};

static usb_callback_t ps3_output_callback;
static int ps3_probe(device_t dev);
static int ps3_attach(device_t dev);
static int ps3_detach(device_t dev);

static void ps3_intr_callback(
    struct usb_xfer *xfer,
    usb_error_t error);

static int ps3_uhid_open(
    struct usb_fifo *fifo,
    int fflags);

static void ps3_uhid_close(
    struct usb_fifo *fifo,
    int fflags);

static int ps3_uhid_ioctl(
    struct usb_fifo *fifo,
    u_long cmd,
    void *addr,
    int fflags);

static int ps3_uhid_ioctl_post(
    struct usb_fifo *fifo,
    u_long cmd,
    void *addr,
    int fflags);

static void ps3_uhid_start_read(
    struct usb_fifo *fifo);

static void ps3_uhid_stop_read(
    struct usb_fifo *fifo);

static void ps3_uhid_start_write(
    struct usb_fifo *fifo);

static void ps3_uhid_stop_write(
    struct usb_fifo *fifo);

#include "ps3_report.h"


static struct usb_fifo_methods ps3_uhid_fifo_methods = {
	.f_open = ps3_uhid_open,
	.f_close = ps3_uhid_close,
	.f_ioctl = ps3_uhid_ioctl,
	.f_ioctl_post = ps3_uhid_ioctl_post,
	.f_start_read = ps3_uhid_start_read,
	.f_stop_read = ps3_uhid_stop_read,
	.f_start_write = ps3_uhid_start_write,
	.f_stop_write = ps3_uhid_stop_write,
	.basename = { "uhid" }
};

static const STRUCT_USB_HOST_ID ps3_devs[] = {
	{
		USB_VPI(
		    PS3_VENDOR_ID,
		    PS3_PRODUCT_ID,
		    0),
	}
};

static const struct usb_config ps3_config[PS3_XFER_COUNT] = {
	[PS3_XFER_IN] = {
		.type = UE_INTERRUPT,
		.endpoint = PS3_INTR_IN,
		.direction = UE_DIR_IN,
		.bufsize = PS3_REPORT_SIZE,
		.frames = 1,
		.flags = {
			.short_xfer_ok = 1,
		},
		.callback = ps3_intr_callback,
		.timeout = 0,
	},
	[PS3_XFER_OUT] = {
		.type = UE_CONTROL,
		.endpoint = 0,
		.direction = UE_DIR_ANY,
		.bufsize = sizeof(struct usb_device_request) + PS3_REPORT_LENGTH,
		.callback = ps3_output_callback,
		.timeout = 1000,
	},
};

static device_method_t ps3_methods[] = {
	DEVMETHOD(device_probe, ps3_probe),
	DEVMETHOD(device_attach, ps3_attach),
	DEVMETHOD(device_detach, ps3_detach),
	DEVMETHOD_END
};

/* Share uhid unit allocation with uhid(4) and hidraw(4). */
static driver_t ps3_driver = {
	"uhid",
	ps3_methods,
	sizeof(struct ps3_softc)
};

DRIVER_MODULE(
    ps3joy,
    uhub,
    ps3_driver,
    NULL,
    NULL);

MODULE_VERSION(
    ps3joy,
    1);

MODULE_DEPEND(
    ps3joy,
    usb,
    1,
    1,
    1);

MODULE_DEPEND(
    ps3joy,
    evdev,
    1,
    1,
    1);

USB_PNP_HOST_INFO(ps3_devs);

static int
ps3_probe(device_t dev)
{
	struct usb_attach_arg *uaa;

	uaa = device_get_ivars(dev);

	if (uaa == NULL)
		return (ENXIO);

	if (uaa->usb_mode != USB_MODE_HOST)
		return (ENXIO);

	if (uaa->info.bIfaceIndex != PS3_INTERFACE)
		return (ENXIO);

	return usbd_lookup_id_by_uaa(
	    ps3_devs,
	    sizeof(ps3_devs),
	    uaa);
}

static int
ps3_uhid_open(
    struct usb_fifo *fifo,
    int fflags)
{
	struct ps3_softc *sc;

	sc = usb_fifo_softc(fifo);

	if (fflags & FWRITE)
		return (usb_fifo_alloc_buffer(fifo, PS3_REPORT_LENGTH + 1,
		    PS3_UHID_FIFO_COUNT) ? ENOMEM : 0);

	if (usb_fifo_alloc_buffer(
	    fifo,
	    sc->sc_uhid_isize,
	    PS3_UHID_FIFO_COUNT) != 0)
		return (ENOMEM);

	return (0);
}

static void
ps3_uhid_close(
    struct usb_fifo *fifo,
    int fflags __unused)
{
	usb_fifo_free_buffer(fifo);
}

static void
ps3_uhid_start_read(struct usb_fifo *fifo __unused)
{
	/* Input runs from attach through detach for both FIFO and evdev. */
}

static void
ps3_uhid_stop_read(struct usb_fifo *fifo __unused)
{
}

static void
ps3_uhid_start_write(
    struct usb_fifo *fifo)
{
	struct ps3_softc *sc = usb_fifo_softc(fifo);

	if (sc->sc_detaching) {
		usb_fifo_get_data_error(fifo);
		return;
	}
	usbd_transfer_start(sc->sc_xfer[PS3_XFER_OUT]);
}

static void
ps3_uhid_stop_write(
    struct usb_fifo *fifo)
{
	struct ps3_softc *sc = usb_fifo_softc(fifo);
	usbd_transfer_stop(sc->sc_xfer[PS3_XFER_OUT]);
}

/* The report ID goes in wValue. Sony omits it from the USB data stage. */
static void
ps3_output_callback(struct usb_xfer *xfer, usb_error_t error)
{
	struct ps3_softc *sc = usbd_xfer_softc(xfer);
	struct usb_fifo *fifo = sc->sc_fifo.fp[USB_FIFO_TX];
	struct usb_device_request req;
	uint8_t report[PS3_REPORT_LENGTH + 1];
	usb_size_t len;

	switch (USB_GET_STATE(xfer)) {
	case USB_ST_SETUP:
	case USB_ST_TRANSFERRED:
		if (!usb_fifo_get_data_linear(fifo, report, sizeof(report), &len, 1))
			return;
		if (len != PS3_REPORT_LENGTH || report[0] != PS3_RPT_ID)
			break;
		req.bmRequestType = UT_WRITE_CLASS_INTERFACE;
		req.bRequest = UR_SET_REPORT;
		USETW2(req.wValue, UHID_OUTPUT_REPORT, PS3_RPT_ID);
		USETW(req.wIndex, PS3_INTERFACE);
		USETW(req.wLength, len - 1);
		usbd_copy_in(usbd_xfer_get_frame(xfer, 0), 0, &req, sizeof(req));
		usbd_copy_in(usbd_xfer_get_frame(xfer, 1), 0, report + 1, len - 1);
		usbd_xfer_set_frame_len(xfer, 0, sizeof(req));
		usbd_xfer_set_frame_len(xfer, 1, len - 1);
		usbd_xfer_set_frames(xfer, 2);
		usbd_transfer_submit(xfer);
		return;
	default:
		if (error == USB_ERR_CANCELLED)
			return;
		break;
	}
	usb_fifo_get_data_error(fifo);
}

static int
ps3_uhid_ioctl(
    struct usb_fifo *fifo,
    u_long cmd,
    void *addr,
    int fflags)
{
	struct ps3_softc *sc;
	struct usb_gen_descriptor *ugd;
	uint8_t report[PS3_REPORT_LENGTH];
	uint32_t size;

	sc = usb_fifo_softc(fifo);

	switch (cmd) {
	case USB_GET_REPORT_DESC:
		ugd = addr;

		size = MIN(
		    ugd->ugd_maxlen,
		    (uint32_t)sizeof(ps3_uhid_report_desc));

		ugd->ugd_actlen = size;

		if (ugd->ugd_data == NULL)
			return (0);

		return copyout(
		    ps3_uhid_report_desc,
		    ugd->ugd_data,
		    size);

	case USB_SET_IMMED:
		if (!(fflags & FREAD))
			return (EPERM);
		return (*(int *)addr ? ENOTSUP : 0);

	case USB_GET_REPORT_ID:
		*(int *)addr = PS3_RPT_ID;
		return (0);

	case USB_GET_REPORT:
		ugd = addr;

		if (!(fflags & FREAD))
			return (EPERM);

		if (ugd->ugd_report_type != UHID_INPUT_REPORT)
			return (ENOTSUP);

		size = MIN(
		    ugd->ugd_maxlen,
		    (uint32_t)PS3_REPORT_LENGTH);

		ugd->ugd_actlen = size;

		if (ugd->ugd_data == NULL)
			return (0);

		mtx_lock(&sc->sc_mtx);
		memcpy(report, sc->sc_last_report, size);
		mtx_unlock(&sc->sc_mtx);
		if (copyout(
		    report,
		    ugd->ugd_data,
		    size) != 0)
			return (EFAULT);

		return (0);

	default:
		return (ENOIOCTL);
	}
}

static int
ps3_uhid_ioctl_post(
    struct usb_fifo *fifo,
    u_long cmd,
    void *addr,
    int fflags)
{
	struct ps3_softc *sc = usb_fifo_softc(fifo);
	struct usb_gen_descriptor *ugd;
	uint8_t report[PS3_REPORT_LENGTH];

	switch (cmd) {
	case USB_GET_DEVICEINFO:
		return (ugen_fill_deviceinfo(fifo, addr));
	case USB_SET_REPORT:
		ugd = addr;
		if (!(fflags & FWRITE))
			return (EPERM);

		if (ugd->ugd_report_type != UHID_OUTPUT_REPORT)
			return (ENOTSUP);
		if (ugd->ugd_maxlen != sizeof(report))
			return (EINVAL);
		if (copyin(ugd->ugd_data, report, sizeof(report)) != 0)
			return (EFAULT);
		if (report[0] != PS3_RPT_ID)
			return (EINVAL);
		if (usbd_req_set_report(sc->sc_udev, NULL, report + 1,
		    sizeof(report) - 1, PS3_INTERFACE, UHID_OUTPUT_REPORT,
		    PS3_RPT_ID) != USB_ERR_NORMAL_COMPLETION)
			return (EIO);
		ugd->ugd_actlen = sizeof(report);
		return (0);

	default:
		return (ENOIOCTL);
	}
}

static int
ps3_attach(device_t dev)
{
	struct ps3_softc *sc;
	struct usb_attach_arg *uaa;
	uint8_t feature[17];
	usb_error_t usb_error;
	int error;

	sc = device_get_softc(dev);
	uaa = device_get_ivars(dev);

	memset(
	    sc,
	    0,
	    sizeof(*sc));

	sc->sc_dev = dev;
	sc->sc_udev = uaa->device;

	mtx_init(
	    &sc->sc_mtx,
	    "ps3joy",
	    NULL,
	    MTX_DEF | MTX_RECURSE);

	/* Genuine Sixaxis pads need GET_REPORT(F2) to stream input on USB. */
	usb_error = usbd_req_get_report(sc->sc_udev, NULL, feature,
	    sizeof(feature), uaa->info.bIfaceIndex, UHID_FEATURE_REPORT, 0xf2);
	if (usb_error == USB_ERR_NORMAL_COMPLETION)
		(void)usbd_req_get_report(sc->sc_udev, NULL, feature, 8,
		    uaa->info.bIfaceIndex, UHID_FEATURE_REPORT, 0xf5);
	else
		device_printf(dev, "Sixaxis input activation: %s\n",
		    usbd_errstr(usb_error));
	sc->sc_last_report[0] = PS3_RPT_ID;
	/* GET_REPORT may precede the first interrupt transfer. */
	sc->sc_last_report[PS3_LEFT_X] = 128;
	sc->sc_last_report[PS3_LEFT_Y] = 128;
	sc->sc_last_report[PS3_RIGHT_X] = 128;
	sc->sc_last_report[PS3_RIGHT_Y] = 128;
	sc->sc_uhid_isize = PS3_REPORT_LENGTH;

	sc->sc_evdev = evdev_alloc();

	if (sc->sc_evdev == NULL) {
		mtx_destroy(&sc->sc_mtx);
		return (ENOMEM);
	}

	evdev_set_name(
	    sc->sc_evdev,
	    "Sony PLAYSTATION(R)3 Controller");

	evdev_set_cdev_mode(sc->sc_evdev, UID_ROOT, GID_OPERATOR, 0640);

	evdev_set_phys(
	    sc->sc_evdev,
	    device_get_nameunit(dev));

	evdev_set_id(
	    sc->sc_evdev,
	    BUS_USB,
	    PS3_VENDOR_ID,
	    PS3_PRODUCT_ID,
	    0);

	evdev_support_event(
	    sc->sc_evdev,
	    EV_KEY);

	evdev_support_event(
	    sc->sc_evdev,
	    EV_ABS);

	evdev_support_event(
	    sc->sc_evdev,
	    EV_SYN);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_A);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_B);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_X);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_Y);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_TL);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_TR);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_TL2);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_TR2);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_THUMBL);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_THUMBR);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_DPAD_UP);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_DPAD_RIGHT);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_DPAD_DOWN);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_DPAD_LEFT);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_SELECT);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_START);

	evdev_support_key(
	    sc->sc_evdev,
	    BTN_MODE);

	evdev_support_abs(
	    sc->sc_evdev,
	    ABS_X,
	    0,
	    255,
	    0,
	    15,
	    1);

	evdev_support_abs(
	    sc->sc_evdev,
	    ABS_Y,
	    0,
	    255,
	    0,
	    15,
	    1);

	evdev_support_abs(
	    sc->sc_evdev,
	    ABS_RX,
	    0,
	    255,
	    0,
	    15,
	    1);

	evdev_support_abs(
	    sc->sc_evdev,
	    ABS_RY,
	    0,
	    255,
	    0,
	    15,
	    1);

	evdev_support_abs(
	    sc->sc_evdev,
	    ABS_Z,
	    0,
	    255,
	    0,
	    0,
	    1);

	evdev_support_abs(
	    sc->sc_evdev,
	    ABS_RZ,
	    0,
	    255,
	    0,
	    0,
	    1);

	error = evdev_register(
	    sc->sc_evdev);

	if (error != 0) {
		evdev_free(sc->sc_evdev);
		sc->sc_evdev = NULL;
		mtx_destroy(&sc->sc_mtx);
		return (error);
	}

	error = usbd_transfer_setup(
	    sc->sc_udev,
	    &uaa->info.bIfaceIndex,
	    sc->sc_xfer,
	    ps3_config,
	    PS3_XFER_COUNT,
	    sc,
	    &sc->sc_mtx);

	if (error != 0) {
		evdev_unregister(sc->sc_evdev);
		evdev_free(sc->sc_evdev);
		sc->sc_evdev = NULL;
		mtx_destroy(&sc->sc_mtx);
		return (error);
	}

	error = usb_fifo_attach(
	    sc->sc_udev,
	    sc,
	    &sc->sc_mtx,
	    &ps3_uhid_fifo_methods,
	    &sc->sc_fifo,
	    device_get_unit(dev),
	    -1,
	    uaa->info.bIfaceIndex,
	    UID_ROOT,
	    GID_OPERATOR,
	    0664);

	if (error != 0) {
		usbd_transfer_unsetup(sc->sc_xfer, PS3_XFER_COUNT);
		evdev_unregister(sc->sc_evdev);
		evdev_free(sc->sc_evdev);
		sc->sc_evdev = NULL;
		mtx_destroy(&sc->sc_mtx);
		return (error);
	}

	mtx_lock(&sc->sc_mtx);
	usbd_transfer_start(sc->sc_xfer[PS3_XFER_IN]);
	mtx_unlock(&sc->sc_mtx);

	device_printf(dev, "ps3joy USB controller attached\n");

	return (0);
}

static int
ps3_detach(device_t dev)
{
	struct ps3_softc *sc;

	sc = device_get_softc(dev);

	mtx_lock(&sc->sc_mtx);
	sc->sc_detaching = true;
	mtx_unlock(&sc->sc_mtx);
	usbd_transfer_unsetup(
	    sc->sc_xfer,
	    PS3_XFER_COUNT);

	usb_fifo_detach(
	    &sc->sc_fifo);

	if (sc->sc_evdev != NULL) {
		evdev_unregister(
		    sc->sc_evdev);
		evdev_free(
		    sc->sc_evdev);
		sc->sc_evdev = NULL;
	}

	mtx_destroy(&sc->sc_mtx);

	sc->sc_udev = NULL;

	return (0);
}

static void
ps3_intr_callback(
    struct usb_xfer *xfer,
    usb_error_t error)
{
	struct ps3_softc *sc;
	struct usb_page_cache *pc;
	uint8_t buf[PS3_REPORT_LENGTH];
	int actlen;
	int i;

	static const struct {
		uint8_t mask;
		uint16_t key;
	} dpad_map[] = {
		{PS3_BTN_SELECT, BTN_SELECT},
		{PS3_BTN_L3, BTN_THUMBL},
		{PS3_BTN_R3, BTN_THUMBR},
		{PS3_BTN_START, BTN_START},
		{PS3_BTN_UP, BTN_DPAD_UP},
		{PS3_BTN_RIGHT, BTN_DPAD_RIGHT},
		{PS3_BTN_DOWN, BTN_DPAD_DOWN},
		{PS3_BTN_LEFT, BTN_DPAD_LEFT}
	};

	static const struct {
		uint8_t mask;
		uint16_t key;
	} button_map[] = {
		{PS3_BTN_L2, BTN_TL2},
		{PS3_BTN_R2, BTN_TR2},
		{PS3_BTN_L1, BTN_TL},
		{PS3_BTN_R1, BTN_TR},
		{PS3_BTN_TRIANGLE, BTN_Y},
		{PS3_BTN_CIRCLE, BTN_B},
		{PS3_BTN_CROSS, BTN_A},
		{PS3_BTN_SQUARE, BTN_X}
	};

	sc = usbd_xfer_softc(xfer);

	switch (USB_GET_STATE(xfer)) {
	case USB_ST_TRANSFERRED:
		actlen = 0;

		usbd_xfer_status(
		    xfer,
		    &actlen,
		    NULL,
		    NULL,
		    NULL);

		if (actlen < PS3_MIN_REPORT_LEN)
			goto submit;

		pc = usbd_xfer_get_frame(
		    xfer,
		    0);

		memset(
		    buf,
		    0,
		    sizeof(buf));

		usbd_copy_out(
		    pc,
		    0,
		    buf,
		    MIN((size_t)actlen, sizeof(buf)));

		if (buf[0] != PS3_RPT_ID)
			goto submit;

		if (sc->sc_fifo.fp[USB_FIFO_RX] != NULL &&
		    usb_fifo_put_bytes_max(
		        sc->sc_fifo.fp[USB_FIFO_RX]) >=
		    PS3_REPORT_LENGTH) {
			usb_fifo_put_data_linear(
			    sc->sc_fifo.fp[USB_FIFO_RX],
			    buf,
			    PS3_REPORT_LENGTH,
			    1);
		}

		for (i = 0; i < nitems(dpad_map); i++) {
			int cur;
			int prev;

			cur =
			    (buf[PS3_BUTTONS_1] &
			    dpad_map[i].mask) != 0;

			if (sc->sc_have_prev)
				prev =
				    (sc->sc_last_report[PS3_BUTTONS_1] &
				    dpad_map[i].mask) != 0;
			else
				prev = -1;

			if (cur != prev)
				evdev_push_key(
				    sc->sc_evdev,
				    dpad_map[i].key,
				    cur);
		}

		for (i = 0; i < nitems(button_map); i++) {
			int cur;
			int prev;

			cur =
			    (buf[PS3_BUTTONS_2] &
			    button_map[i].mask) != 0;

			if (sc->sc_have_prev)
				prev =
				    (sc->sc_last_report[PS3_BUTTONS_2] &
				    button_map[i].mask) != 0;
			else
				prev = -1;

			if (cur != prev)
				evdev_push_key(
				    sc->sc_evdev,
				    button_map[i].key,
				    cur);
		}

		{
			int cur;
			int prev;

			cur =
			    (buf[PS3_BUTTONS_3] &
			    PS3_BTN_PS) != 0;

			if (sc->sc_have_prev)
				prev =
				    (sc->sc_last_report[PS3_BUTTONS_3] &
				    PS3_BTN_PS) != 0;
			else
				prev = -1;

			if (cur != prev)
				evdev_push_key(
				    sc->sc_evdev,
				    BTN_MODE,
				    cur);
		}

		if (!sc->sc_have_prev ||
		    buf[PS3_LEFT_X] !=
		    sc->sc_last_report[PS3_LEFT_X])
			evdev_push_abs(
			    sc->sc_evdev,
			    ABS_X,
			    buf[PS3_LEFT_X]);

		if (!sc->sc_have_prev ||
		    buf[PS3_LEFT_Y] !=
		    sc->sc_last_report[PS3_LEFT_Y])
			evdev_push_abs(
			    sc->sc_evdev,
			    ABS_Y,
			    buf[PS3_LEFT_Y]);

		if (!sc->sc_have_prev ||
		    buf[PS3_RIGHT_X] !=
		    sc->sc_last_report[PS3_RIGHT_X])
			evdev_push_abs(
			    sc->sc_evdev,
			    ABS_RX,
			    buf[PS3_RIGHT_X]);

		if (!sc->sc_have_prev ||
		    buf[PS3_RIGHT_Y] !=
		    sc->sc_last_report[PS3_RIGHT_Y])
			evdev_push_abs(
			    sc->sc_evdev,
			    ABS_RY,
			    buf[PS3_RIGHT_Y]);

		if (!sc->sc_have_prev ||
		    buf[PS3_L2_OFFSET] !=
		    sc->sc_last_report[PS3_L2_OFFSET])
			evdev_push_abs(
			    sc->sc_evdev,
			    ABS_Z,
			    buf[PS3_L2_OFFSET]);

		if (!sc->sc_have_prev ||
		    buf[PS3_R2_OFFSET] !=
		    sc->sc_last_report[PS3_R2_OFFSET])
			evdev_push_abs(
			    sc->sc_evdev,
			    ABS_RZ,
			    buf[PS3_R2_OFFSET]);

		evdev_sync(sc->sc_evdev);

		memcpy(sc->sc_last_report, buf, sizeof(buf));

		sc->sc_have_prev = 1;

		goto submit;

	case USB_ST_SETUP:
		goto submit;

	default:
		if (error == USB_ERR_STALLED)
			usbd_xfer_set_stall(xfer);
		if (error != USB_ERR_CANCELLED)
			goto submit;

		return;
	}

submit:
	usbd_xfer_set_frame_len(
	    xfer,
	    0,
	    PS3_REPORT_SIZE);

	usbd_transfer_submit(xfer);
}