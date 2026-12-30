/* SPDX-License-Identifier: MIT */
/*
 * FreeBSD display DDC transactions. Keep the display driver's adapter lock
 * and runtime power reference for the entire transfer, including repeated
 * STARTs. GPIO edges run directly through the pins supplied by the adapter.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/time.h>
#include <linux/i2c-algo-bit.h>
#include <drm/display/drm_ddc.h>

struct ddc_wire {
	struct i2c_algo_bit_data *pins;
	sbintime_t stretch;
	int half_us;
};

static int
ddc_raise(struct ddc_wire *w)
{
	struct i2c_algo_bit_data *p = w->pins;

	p->setscl(p->data, 1);
	if (p->getscl && !p->getscl(p->data)) {
		sbintime_t deadline = sbinuptime() + w->stretch;

		while (!p->getscl(p->data)) {
			if (sbinuptime() >= deadline)
				return (-ETIMEDOUT);
			DELAY(2);
		}
	}
	DELAY(w->half_us);
	return (0);
}

static int
ddc_start(struct ddc_wire *w)
{
	struct i2c_algo_bit_data *p = w->pins;
	int error;

	p->setsda(p->data, 1);
	DELAY(w->half_us);
	error = ddc_raise(w);
	if (error)
		return (error);
	if (!p->getsda(p->data))
		return (-EBUSY);
	p->setsda(p->data, 0);
	DELAY(w->half_us);
	p->setscl(p->data, 0);
	return (0);
}

static int
ddc_stop(struct ddc_wire *w)
{
	struct i2c_algo_bit_data *p = w->pins;
	int error;

	p->setsda(p->data, 0);
	DELAY(w->half_us);
	error = ddc_raise(w);
	p->setsda(p->data, 1);
	DELAY(w->half_us);
	return (error);
}

/* Release SDA for input. On Intel GPIO, reading SDA changes its direction,
 * so only sample on input cycles. */
static int
ddc_clock(struct ddc_wire *w, int high, unsigned *sample)
{
	struct i2c_algo_bit_data *p = w->pins;
	int error;

	p->setsda(p->data, high);
	DELAY(w->half_us);
	error = ddc_raise(w);
	if (!error && sample)
		*sample = (*sample << 1) | !!p->getsda(p->data);
	p->setscl(p->data, 0);
	return (error);
}

static int
ddc_send(struct ddc_wire *w, uint8_t byte)
{
	unsigned nack = 0;
	int error;

	for (unsigned bit = 128; bit; bit >>= 1) {
		error = ddc_clock(w, !!(byte & bit), NULL);
		if (error)
			return (error);
	}
	error = ddc_clock(w, 1, &nack);
	if (error)
		return (error);
	return (nack ? -ENXIO : 0);
}

static int
ddc_read(struct ddc_wire *w, uint8_t *byte, bool last)
{
	unsigned value = 0;
	int error;

	for (int bit = 0; bit < 8; bit++) {
		error = ddc_clock(w, 1, &value);
		if (error)
			return (error);
	}
	error = ddc_clock(w, last, NULL);
	if (!error)
		*byte = value;
	return (error);
}

int
drm_ddc_gpio(struct i2c_adapter *a, struct i2c_msg *msgs, int count)
{
	struct i2c_algo_bit_data *p = a->algo_data;
	struct ddc_wire w;
	bool started = false;
	int error = 0;

	if (!p || !p->setsda || !p->setscl || !p->getsda || count <= 0)
		return (-EINVAL);
	for (int i = 0; i < count; i++) {
		if (msgs[i].addr > 127 || (msgs[i].len && !msgs[i].buf) ||
		    (msgs[i].flags & ~(I2C_M_RD | I2C_M_NOSTART | I2C_M_STOP)))
			return (-EINVAL);
	}
	w.pins = p;
	w.half_us = p->udelay > 1 ? p->udelay / 2 : 1;
	w.stretch = p->timeout > 0 ? (SBT_1S / hz) * p->timeout : 25 * SBT_1MS;
	if (p->pre_xfer && (error = p->pre_xfer(a)) != 0)
		return (error);
	for (int i = 0; i < count && !error; i++) {
		struct i2c_msg *m = &msgs[i];
		bool rd = m->flags & I2C_M_RD;
		bool join = !(m->flags & I2C_M_STOP) && i + 1 < count &&
		    (msgs[i + 1].flags & I2C_M_NOSTART) &&
		    (msgs[i + 1].flags & I2C_M_RD) && msgs[i + 1].len;

		if (!started || !(m->flags & I2C_M_NOSTART)) {
			error = ddc_start(&w);
			if (error)
				break;
			started = true;
			error = ddc_send(&w, (m->addr << 1) | rd);
		}
		for (unsigned j = 0; !error && j < m->len; j++)
			error = rd ? ddc_read(&w, &m->buf[j], !join && j + 1 == m->len) :
			    ddc_send(&w, m->buf[j]);
		if (!error && (m->flags & I2C_M_STOP)) {
			error = ddc_stop(&w);
			started = false;
		}
	}
	if (started) {
		int stop_error = ddc_stop(&w);
		if (!error)
			error = stop_error;
	}
	if (p->post_xfer)
		p->post_xfer(a);
	return (error ? error : count);
}

int
drm_ddc_transfer_locked(struct i2c_adapter *a, struct i2c_msg *msgs, int count)
{
	int ret, attempts = a->retries > 0 ? a->retries : 1;

	if (count <= 0 || !msgs)
		return (-EINVAL);
	do {
		if (a->algo && a->algo->master_xfer)
			ret = a->algo->master_xfer(a, msgs, count);
		else
			ret = drm_ddc_gpio(a, msgs, count);
	} while (ret == -EAGAIN && --attempts);
	return (ret);
}

int
drm_ddc_transfer(struct i2c_adapter *a, struct i2c_msg *msgs, int count)
{
	int ret;

	if (a->lock_ops)
		a->lock_ops->lock_bus(a, 0);
	ret = drm_ddc_transfer_locked(a, msgs, count);
	if (a->lock_ops)
		a->lock_ops->unlock_bus(a, 0);
	return (ret);
}
