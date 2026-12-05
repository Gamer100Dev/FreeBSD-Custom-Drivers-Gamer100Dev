/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/malloc.h>
#include <sys/systm.h>
#include "device_if.h"
#include "if_mt7902_native.h"

/* Verify registration without invoking shutdown on the machine's real adapter. */
static int
check_method(void)
{
	driver_t **drivers;
	int count, error;

	error = devclass_get_drivers(devclass_find("pci"), &drivers, &count);
	if (error != 0)
		return (error);
	error = ENOENT;
	for (int i = 0; i < count; i++) {
		if (strcmp(drivers[i]->name, "mt7902_native") != 0)
			continue;
		for (kobj_method_t *m = drivers[i]->methods; m->desc != NULL; m++)
			if (m->desc == &device_shutdown_desc)
				error = 0;
		break;
	}
	free(drivers, M_TEMP);
	return (error);
}

struct sender {
	struct mt7902_softc *sc;
	struct task task;
	int error;
};

static void
send_command(void *arg, int pending __unused)
{
	struct sender *s = arg;

	s->error = mt7902_mcu_send_cmd(s->sc, 1, NULL, 0, true);
}

static int
run_test(void)
{
	struct mt7902_softc *sc;
	struct mt7902_dma_buffer buf = { .len = 4096 };
	struct sender s;
	int error;
	bool admitted;

	error = check_method();
	if (error != 0)
		return (error);
	sc = malloc(sizeof(*sc), M_DEVBUF, M_WAITOK | M_ZERO);
	mtx_init(&sc->mtx, "shutdown test", NULL, MTX_DEF);
	sx_init(&sc->mcu_sx, "test MCU mailbox");
	cv_init(&sc->mcu_cv, "test MCU reply");
	sc->tx_mcu.buf = &buf;
	s.sc = sc;
	s.error = 0;
	TASK_INIT(&s.task, 0, send_command, &s);

	/* Hold the response mailbox while a real sender enters the driver. */
	sx_xlock(&sc->mcu_sx);
	taskqueue_enqueue(taskqueue_thread, &s.task);
	mtx_lock(&sc->mtx);
	for (int i = 0; i < 100 && sc->mcu_users == 0; i++) {
		mtx_unlock(&sc->mtx);
		pause("mtadmit", MAX(1, hz / 100));
		mtx_lock(&sc->mtx);
	}
	admitted = sc->mcu_users == 1;
	sc->mcu_waiting = 1;
	sc->mcu_error = EINPROGRESS;
	mt7902_quiesce_locked(sc);
	if (!admitted || sc->mcu_waiting || sc->mcu_error != ENXIO)
		error = EIO;
	mtx_unlock(&sc->mtx);
	sx_xunlock(&sc->mcu_sx);
	taskqueue_drain(taskqueue_thread, &s.task);

	if (s.error != ENXIO || sc->mcu_users != 0)
		error = EIO;
	/* Late commands must return before accessing an unallocated ring. */
	sc->tx_mcu.buf = NULL;
	if (mt7902_mcu_send_cmd(sc, 1, NULL, 0, false) != ENXIO)
		error = EIO;
	cv_destroy(&sc->mcu_cv);
	sx_destroy(&sc->mcu_sx);
	mtx_destroy(&sc->mtx);
	free(sc, M_DEVBUF);
	printf("mt7902 shutdown test: newbus method and MCU cancellation: %d\n", error);
	return (error);
}

static int
test_event(module_t mod __unused, int event, void *arg __unused)
{
	switch (event) {
	case MOD_LOAD:
		return (run_test());
	case MOD_UNLOAD:
		return (0);
	default:
		return (EOPNOTSUPP);
	}
}

static moduledata_t test_module = { "mt7902_shutdown_test", test_event, NULL };
DECLARE_MODULE(mt7902_shutdown_test, test_module, SI_SUB_DRIVERS, SI_ORDER_ANY);
MODULE_DEPEND(mt7902_shutdown_test, mt7902_native, 1, 1, 1);
