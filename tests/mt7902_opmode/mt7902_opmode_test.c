/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/module.h>
#include <sys/systm.h>

#include "if_mt7902_native.h"
#include <net80211/ieee80211_vht.h>

static int
run_test(void)
{
	static const struct {
		uint32_t flags;
		enum net80211_sta_rx_bw ht_width;
		uint16_t local_tx_map;
		uint8_t expected;
	} cases[] = {
		{ IEEE80211_CHAN_VHT20, NET80211_STA_RX_BW_20, 0xfffa, 16 },
		{ IEEE80211_CHAN_VHT40U, NET80211_STA_RX_BW_40, 0xfffa, 17 },
		{ IEEE80211_CHAN_VHT80, NET80211_STA_RX_BW_40, 0xfffa, 18 },
		{ IEEE80211_CHAN_VHT80, NET80211_STA_RX_BW_20, 0xfffa, 16 },
		{ IEEE80211_CHAN_VHT80, NET80211_STA_RX_BW_40, 0xfffe, 2 },
	};
	struct ieee80211_channel channel = { 0 };
	struct ieee80211_node *ni;
	struct ieee80211vap *vap;
	uint8_t mode;
	int error;

	vap = malloc(sizeof(*vap), M_DEVBUF, M_WAITOK | M_ZERO);
	ni = malloc(sizeof(*ni), M_DEVBUF, M_WAITOK | M_ZERO);
	ni->ni_vap = vap;
	ni->ni_chan = &channel;
	vap->iv_bss = ni;
	ni->ni_vht_mcsinfo.rx_mcs_map = 0xfffa;
	error = 0;
	for (unsigned int i = 0; i < nitems(cases); i++) {
		channel.ic_flags = IEEE80211_CHAN_A | cases[i].flags;
		ni->ni_chw = cases[i].ht_width;
		vap->iv_vht_cap.supp_mcs.tx_mcs_map = cases[i].local_tx_map;
		ieee80211_setup_vht_rates(ni);
		mode = mt7902_peer_opmode(ni);
		if (mode != cases[i].expected) {
			printf("mt7902 opmode case %u: got %u, expected %u\n",
			    i, mode, cases[i].expected);
			error = EIO;
			break;
		}
	}
	free(ni, M_DEVBUF);
	free(vap, M_DEVBUF);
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

static moduledata_t test_module = {
	"mt7902_opmode_test", test_event, NULL
};
DECLARE_MODULE(mt7902_opmode_test, test_module, SI_SUB_DRIVERS, SI_ORDER_ANY);
MODULE_DEPEND(mt7902_opmode_test, mt7902_native, 1, 1, 1);
