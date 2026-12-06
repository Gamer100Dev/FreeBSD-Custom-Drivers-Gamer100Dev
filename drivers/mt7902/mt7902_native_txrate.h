/*-
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * Legacy rate order is also the firmware rate-mask order. On 5 GHz the
 * mask starts at the first OFDM rate. TXD6 uses mode[9:6] and index[5:0].
 */
#ifndef _MT7902_NATIVE_TXRATE_H_
#define _MT7902_NATIVE_TXRATE_H_

#define MT7902_FIRST_OFDM	4
#define MT7902_OFDM_MODE	(1U << 6)
static const struct {
	uint8_t rate;		/* net80211 units of 500 Kbit/s */
	uint8_t txd_rate;
} mt7902_legacy_rates[] = {
	{ 2, 0 }, { 4, 1 }, { 11, 2 }, { 22, 3 },
	{ 12, MT7902_OFDM_MODE | 11 }, { 18, MT7902_OFDM_MODE | 15 },
	{ 24, MT7902_OFDM_MODE | 10 }, { 36, MT7902_OFDM_MODE | 14 },
	{ 48, MT7902_OFDM_MODE | 9 },  { 72, MT7902_OFDM_MODE | 13 },
	{ 96, MT7902_OFDM_MODE | 8 },  { 108, MT7902_OFDM_MODE | 12 },
};
#define MT7902_N_LEGACY_RATES	(sizeof(mt7902_legacy_rates) / sizeof(mt7902_legacy_rates[0]))

static inline int
mt7902_legacy_rate_index(uint8_t rate)
{
	for (unsigned int i = 0; i < MT7902_N_LEGACY_RATES; i++)
		if (mt7902_legacy_rates[i].rate == rate)
			return ((int)i);
	return (-1);
}

/* Zero in IEEE rate units means no advertised basic rate. */
static inline uint8_t
mt7902_lowest_basic_rate(uint16_t mask, bool band2)
{
	unsigned int first = band2 ? 0 : MT7902_FIRST_OFDM;
	uint8_t lowest = 0;

	for (unsigned int i = first; i < MT7902_N_LEGACY_RATES; i++) {
		uint8_t rate = mt7902_legacy_rates[i].rate;
		if ((mask & (1U << (i - first))) != 0 &&
		    (lowest == 0 || rate < lowest))
			lowest = rate;
	}
	return (lowest);
}

/* A negative result leaves ordinary unicast data under firmware rate control. */
static inline int
mt7902_fixed_txrate(bool data, bool multicast, bool eapol, uint8_t requested,
    uint8_t basic, bool band2)
{
	int i;

	if (requested != 0) {
		i = mt7902_legacy_rate_index(requested);
		if (i >= 0)
			return (mt7902_legacy_rates[i].txd_rate);
	}
	if (data && !multicast && !eapol)
		return (-1);
	i = mt7902_legacy_rate_index(basic);
	if (i < 0 || (!band2 && i < MT7902_FIRST_OFDM))
		i = band2 ? 0 : MT7902_FIRST_OFDM;
	return (mt7902_legacy_rates[i].txd_rate);
}
#endif
