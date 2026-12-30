/* SPDX-License-Identifier: MIT */
/* Keep native ACPICA and newbus types out of the Linux device namespace. */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/bus.h>
#include <sys/lock.h>
#include <sys/mutex.h>
#include <contrib/dev/acpica/include/acpi.h>
#include <dev/acpica/acpivar.h>

#include "i915_acpi_native.h"

bool
i915_acpi_idle_target(void)
{
	struct acpi_softc *sc;

	/*
	 * acpi_EnterSleepState sets acpi_sstate immediately before suspending
	 * the bus and keeps the topology lock through DEVICE_SUSPEND. Never
	 * acquire it here. A switcheroo call outside a bus transition does
	 * not request a system sleep state.
	 */
	if (!mtx_owned(bus_topo_mtx()))
		return true;
	sc = devclass_get_softc(devclass_find("acpi"), 0);
	return sc == NULL || sc->acpi_sstate < ACPI_STATE_S3;
}
