#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include "../drivers/mt7902/mt7902_native_txrate.h"

int
main(void)
{
	static const uint8_t rates[] = {2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108};
	static const uint8_t encoded[] = {0, 1, 2, 3, 75, 79, 74, 78, 73, 77, 72, 76};
	uint8_t basic;

	for (unsigned int i = 0; i < sizeof(rates); i++) {
		assert(mt7902_legacy_rate_index(rates[i]) == (int)i);
		/* Each negotiated basic rate and each explicit BPF override. */
		basic = mt7902_lowest_basic_rate(1U << i, true);
		assert(basic == rates[i]);
		assert(mt7902_fixed_txrate(true, false, true, 0, basic, true) == encoded[i]);
		assert(mt7902_fixed_txrate(true, false, false, rates[i], 48, true) == encoded[i]);
		if (i >= 4) {
			basic = mt7902_lowest_basic_rate(1U << (i - 4), false);
			assert(basic == rates[i]);
			assert(mt7902_fixed_txrate(true, false, true, 0, basic, false) == encoded[i]);
		}
	}
	/* With 11 Mbps CCK and 6 Mbps OFDM marked basic, use 6 Mbps. */
	assert(mt7902_lowest_basic_rate(0x18, true) == 12);
	assert(mt7902_lowest_basic_rate(0, false) == 0);
	assert(mt7902_legacy_rate_index(7) == -1);

	/* Unicast EAPOL before rate negotiation, on each band. */
	assert(mt7902_fixed_txrate(true, false, true, 0, 0, true) == 0);
	assert(mt7902_fixed_txrate(true, false, true, 0, 0, false) == 75);
	/* A cached CCK rate is unusable on a 5 GHz scan channel. */
	assert(mt7902_fixed_txrate(false, false, false, 0, 4, false) == 75);

	assert(mt7902_fixed_txrate(true, false, false, 0, 2, true) == -1);
	assert(mt7902_fixed_txrate(false, false, false, 0, 22, true) == 3);
	assert(mt7902_fixed_txrate(true, true, false, 0, 24, false) == 74);
	puts("MT7902 EAPOL, raw, management and multicast rate selection passed");
	return (0);
}
