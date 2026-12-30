/* SPDX-License-Identifier: MIT */
/*
 * Snapshot FreeBSD loader SMBIOS fields used by the DRM panel and Intel
 * display quirk tables. See stand/libsa/smbios.c. Never print serial data.
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <drm/display/drm_panel_id.h>

static const char * const keys[DMI_STRING_MAX] = {
	[DMI_SYS_VENDOR] = "smbios.system.maker",
	[DMI_PRODUCT_NAME] = "smbios.system.product",
	[DMI_PRODUCT_VERSION] = "smbios.system.version",
	[DMI_PRODUCT_SKU] = "smbios.system.sku",
	[DMI_BOARD_NAME] = "smbios.planar.product",
	[DMI_BOARD_SERIAL] = "smbios.planar.serial",
	[DMI_BOARD_VENDOR] = "smbios.planar.maker",
	[DMI_BIOS_DATE] = "smbios.bios.reldate",
	[DMI_BIOS_VERSION] = "smbios.bios.version",
};
static char *identity[DMI_STRING_MAX];

static void
load_panel_id(void *arg)
{
	for (unsigned i = 0; i < nitems(keys); i++)
		if (keys[i])
			identity[i] = kern_getenv(keys[i]);
}
SYSINIT(drm_panel_id_load, SI_SUB_KLD, SI_ORDER_MIDDLE, load_panel_id, NULL);

static void
unload_panel_id(void *arg)
{
	for (unsigned i = 0; i < nitems(identity); i++) {
		if (identity[i])
			freeenv(identity[i]);
		identity[i] = NULL;
	}
}
SYSUNINIT(drm_panel_id_unload, SI_SUB_KLD, SI_ORDER_MIDDLE, unload_panel_id, NULL);

const char *
drm_panel_identity(enum dmi_field field)
{
	return (unsigned)field < nitems(identity) ? identity[field] : NULL;
}

bool
drm_panel_equals(enum dmi_field field, const char *expected)
{
	const char *id = drm_panel_identity(field);

	return id && expected && !strcmp(id, expected);
}

/* Find one matching rule. Missing fields must fail even for empty
 * substrings. An empty first slot terminates the entire rule table.
 */
const struct dmi_system_id *
drm_panel_find(const struct dmi_system_id *rule)
{
	while (rule->matches[0].slot) {
		unsigned i;

		for (i = 0; i < nitems(rule->matches); i++) {
			const struct dmi_strmatch *m = &rule->matches[i];
			const char *id;

			if (!m->slot)
				return rule;
			id = drm_panel_identity(m->slot);
			if (!id || (m->exact_match ? strcmp(id, m->substr) != 0 :
			    strstr(id, m->substr) == NULL))
				break;
		}
		if (i == nitems(rule->matches))
			return rule;
		rule++;
	}
	return NULL;
}

int
drm_panel_apply(const struct dmi_system_id *rules)
{
	int n = 0;

	for (const struct dmi_system_id *r = drm_panel_find(rules); r;
	    r = drm_panel_find(r + 1)) {
		n++;
		if (r->callback && r->callback(r))
			break;
	}
	return n;
}
