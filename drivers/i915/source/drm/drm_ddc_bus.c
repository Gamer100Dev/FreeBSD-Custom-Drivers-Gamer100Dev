/* SPDX-License-Identifier: MIT */
/*
 * FreeBSD display DDC bus. Each channel gets its own child and drain
 * lock. No global adapter registry, and no global lock on I/O.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/bus.h>
#include <sys/lock.h>
#include <sys/malloc.h>
#include <sys/module.h>
#include <sys/sx.h>
#include <dev/iicbus/iicbus.h>
#include <dev/iicbus/iiconf.h>
#include "iicbus_if.h"
#include <linux/i2c.h>
#include <drm/display/drm_ddc.h>

struct ddc_channel {
	struct sx guard;
	struct i2c_adapter *adapter;
};

static int
ddc_validate(const struct i2c_adapter_quirks *q, struct iic_msg *v, uint32_t n)
{
	bool combined;

	if (!n || n > INT_MAX)
		return (IIC_ESTATUS);
	combined = q && (q->flags & I2C_AQ_COMB);
	if (combined && n > 2)
		return (IIC_ENOTSUPP);
	if (!combined && q && q->max_num_msgs > 0 && n > (uint32_t)q->max_num_msgs)
		return (IIC_ENOTSUPP);
	if (combined && n == 2) {
		if (((q->flags & I2C_AQ_COMB_WRITE_FIRST) && (v[0].flags & IIC_M_RD)) ||
		    ((q->flags & I2C_AQ_COMB_READ_SECOND) && !(v[1].flags & IIC_M_RD)) ||
		    ((q->flags & I2C_AQ_COMB_SAME_ADDR) && (v[0].slave >> 1) != (v[1].slave >> 1)))
			return (IIC_ENOTSUPP);
	}
	for (unsigned i = 0; i < n; i++) {
		bool read = v[i].flags & IIC_M_RD;
		uint16_t limit;

		if (v[i].slave > 255 || (v[i].len && !v[i].buf))
			return (IIC_ESTATUS);
		if (!q)
			continue;
		if (v[i].len == 0 && (q->flags & (read ?
		    I2C_AQ_NO_ZERO_LEN_READ : I2C_AQ_NO_ZERO_LEN_WRITE)))
			return (IIC_ENOTSUPP);
		if (combined && n == 2)
			limit = i ? q->max_comb_2nd_msg_len : q->max_comb_1st_msg_len;
		else
			limit = read ? q->max_read_len : q->max_write_len;
		if (limit && v[i].len > limit)
			return (IIC_ENOTSUPP);
	}
	return (IIC_NOERR);
}

static int
ddc_bus_transfer(device_t dev, struct iic_msg *v, uint32_t n)
{
	struct ddc_channel *sc = device_get_softc(dev);
	struct i2c_msg local[4], *msg = local;
	int error;

	sx_xlock(&sc->guard);
	if (!sc->adapter) {
		error = IIC_EBUSERR;
		goto out;
	}
	error = ddc_validate(sc->adapter->quirks, v, n);
	if (error)
		goto out;
	if (n > nitems(local)) {
		msg = mallocarray(n, sizeof(*msg), M_DEVBUF, M_NOWAIT);
		if (!msg) {
			error = IIC_ERESOURCE;
			goto out;
		}
	}
	for (unsigned i = 0; i < n; i++) {
		msg[i].addr = v[i].slave >> 1;
		msg[i].len = v[i].len;
		msg[i].buf = v[i].buf;
		msg[i].flags = (v[i].flags & IIC_M_RD) ? I2C_M_RD : 0;
		if (v[i].flags & IIC_M_NOSTART)
			msg[i].flags |= I2C_M_NOSTART;
		if (i + 1 < n && !(v[i].flags & IIC_M_NOSTOP))
			msg[i].flags |= I2C_M_STOP;
		if ((v[i].flags & IIC_M_RD) && v[i].len)
			bzero(v[i].buf, v[i].len);
	}
	error = drm_ddc_transfer(sc->adapter, msg, n);
	if (msg != local)
		free(msg, M_DEVBUF);
	if (error < 0)
		error = errno2iic(-error);
	else
		error = (uint32_t)error == n ? IIC_NOERR : IIC_EUNDERFLOW;
out:
	sx_xunlock(&sc->guard);
	return (error);
}

/* No slave address or open session survives a display transaction. */
static int
ddc_bus_reset(device_t dev, u_char speed, u_char addr, u_char *oldaddr)
{
	struct ddc_channel *sc = device_get_softc(dev);
	int status;

	sx_xlock(&sc->guard);
	if (oldaddr)
		*oldaddr = 0;
	status = sc->adapter ? IIC_ENOADDR : IIC_EBUSERR;
	sx_xunlock(&sc->guard);
	return (status);
}

static int
ddc_bus_probe(device_t dev)
{
	struct i2c_adapter *a = device_get_ivars(dev);

	if (!a)
		return (ENXIO);
	device_set_desc_copy(dev, a->name);
	return (BUS_PROBE_NOWILDCARD);
}

static int
ddc_bus_attach(device_t dev)
{
	struct ddc_channel *sc = device_get_softc(dev);
	device_t child;
	int error;

	sx_init(&sc->guard, "DRM DDC channel");
	sc->adapter = device_get_ivars(dev);
	child = device_add_child(dev, "iicbus", DEVICE_UNIT_ANY);
	error = child ? device_probe_and_attach(child) : ENXIO;
	if (error) {
		if (child)
			device_delete_child(dev, child);
		sx_destroy(&sc->guard);
	}
	return (error);
}

static int
ddc_bus_detach(device_t dev)
{
	struct ddc_channel *sc = device_get_softc(dev);
	int error;

	error = device_delete_children(dev);
	if (error)
		return (error);
	sx_destroy(&sc->guard);
	return (0);
}

static device_method_t ddc_methods[] = {
	DEVMETHOD(device_probe, ddc_bus_probe),
	DEVMETHOD(device_attach, ddc_bus_attach),
	DEVMETHOD(device_detach, ddc_bus_detach),
	DEVMETHOD(device_suspend, bus_generic_suspend),
	DEVMETHOD(device_resume, bus_generic_resume),
	DEVMETHOD(iicbus_transfer, ddc_bus_transfer),
	DEVMETHOD(iicbus_reset, ddc_bus_reset),
	DEVMETHOD(iicbus_callback, iicbus_null_callback),
	DEVMETHOD_END
};
static driver_t ddc_driver = {
	"drmddc", ddc_methods, sizeof(struct ddc_channel)
};
DRIVER_MODULE(drmddc, drmn, ddc_driver, 0, 0);
DRIVER_MODULE(drmddc, drm, ddc_driver, 0, 0);
DRIVER_MODULE(iicbus, drmddc, iicbus_driver, 0, 0);
MODULE_DEPEND(drmn, iicbus, IICBUS_MINVER, IICBUS_PREFVER, IICBUS_MAXVER);

int
drm_ddc_register(struct i2c_adapter *a)
{
	device_t parent, child;
	int error = ENXIO;

	if (!a->name[0] || !a->dev.parent || !(parent = a->dev.parent->bsddev))
		return (-EINVAL);
	bus_topo_lock();
	child = device_add_child(parent, "drmddc", DEVICE_UNIT_ANY);
	if (child) {
		device_set_ivars(child, a);
		error = device_probe_and_attach(child);
		if (error) {
			device_set_ivars(child, NULL);
			device_delete_child(parent, child);
		}
	}
	bus_topo_unlock();
	return (-error);
}

void
drm_ddc_unregister(struct i2c_adapter *a)
{
	devclass_t dc;

	bus_topo_lock();
	dc = devclass_find("drmddc");
	/* Unit numbers can contain holes after an MST branch disconnects. */
	for (int i = 0; dc && i < devclass_get_maxunit(dc); i++) {
		device_t child = devclass_get_device(dc, i);

		if (!child || device_get_ivars(child) != a)
			continue;
		device_set_ivars(child, NULL);
		if (device_is_attached(child)) {
			struct ddc_channel *sc = device_get_softc(child);

			/* Even a busy child must lose all access to the adapter
			 * before the caller can release its storage. */
			sx_xlock(&sc->guard);
			sc->adapter = NULL;
			sx_xunlock(&sc->guard);
		}
		if (device_delete_child(device_get_parent(child), child))
			device_printf(child, "DDC detached, child still busy\n");
		break;
	}
	bus_topo_unlock();
}
