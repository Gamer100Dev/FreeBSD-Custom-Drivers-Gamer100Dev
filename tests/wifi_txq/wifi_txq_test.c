/* SPDX-License-Identifier: BSD-2-Clause */
#include <sys/param.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/systm.h>
#include "if_mt7902_native.h"
#include "rtw88_native_edca.h"

/* Real mbuf queue links; the scheduler never touches packet storage. */
static struct mbuf frames[64];
#define CHECK(x) do { \
	if (!(x)) { \
		printf("wifi_txq_test failed at line %d: %s\n", __LINE__, #x); \
		return (EINVAL); \
	} \
} while (0)

static int
run_test(void)
{
	struct wifi_txq q;
	struct mbufq drain;
	struct mbuf *m;
	struct wmeParams p = { .wmep_logcwmin = 3, .wmep_logcwmax = 4,
	    .wmep_aifsn = 2, .wmep_txopLimit = 47 };
	unsigned int ac, counts[WME_NUM_AC] = {0};

	CHECK(mt7902_lmac_ac(WME_AC_BK) == 0 && mt7902_lmac_ac(WME_AC_BE) == 1);
	CHECK(mt7902_lmac_ac(WME_AC_VI) == 2 && mt7902_lmac_ac(WME_AC_VO) == 3);
	CHECK(rtw88_edca_value(0xf8000000, &p, 9, 16) == 0xf82f4322);
	CHECK(rtw88_edca_value(0, &p, 20, 10) == 0x002f4332);
	p.wmep_txopLimit = 0xff;
	p.wmep_aifsn = 15;
	CHECK(rtw88_edca_value(0, &p, 20, 10) == 0x00ff43ff);

	wifi_txq_init(&q, 64);
	CHECK(wifi_txq_take(&q, &ac) == NULL);
	CHECK(wifi_txq_enqueue(&q, frames, WME_NUM_AC) == EINVAL);
	for (int i = 0; i < 16; i++)
		for (unsigned int j = 0; j < WME_NUM_AC; j++)
			CHECK(wifi_txq_enqueue(&q, &frames[16 * j + i], j) == 0);
	for (int i = 0; i < 20; i++) {
		m = wifi_txq_take(&q, &ac);
		CHECK(m == &frames[16 * ac + counts[ac]]);
		counts[ac]++;
		wifi_txq_finish(&q);
	}
	CHECK(counts[WME_AC_VO] == 8 && counts[WME_AC_VI] == 6);
	CHECK(counts[WME_AC_BE] == 4 && counts[WME_AC_BK] == 2);
	for (ac = 0; ac < WME_NUM_AC; ac++)
		CHECK(q.dequeued[ac] == counts[ac]);
	mbufq_init(&drain, 64);
	wifi_txq_flush(&q, &drain);
	CHECK(mbufq_len(&drain) == 44 && q.pending == 0);
	while (mbufq_dequeue(&drain) != NULL)
		continue;

	wifi_txq_init(&q, 8);
	for (int i = 0; i < 5; i++)
		CHECK(wifi_txq_enqueue(&q, &frames[i], WME_AC_BE) == 0);
	CHECK(wifi_txq_enqueue(&q, &frames[5], WME_AC_BE) == ENOBUFS);
	CHECK(wifi_txq_enqueue(&q, &frames[5], WME_AC_BK) == 0);
	CHECK(wifi_txq_enqueue(&q, &frames[6], WME_AC_VI) == 0);
	CHECK(wifi_txq_enqueue(&q, &frames[7], WME_AC_VO) == 0);
	m = wifi_txq_take(&q, &ac);
	CHECK(m == &frames[7] && ac == WME_AC_VO);
	CHECK(wifi_txq_enqueue(&q, &frames[8], WME_AC_VO) == ENOBUFS);
	wifi_txq_retry(&q, m, ac);
	CHECK(q.dequeued[WME_AC_VO] == 0);
	CHECK(wifi_txq_take(&q, &ac) == m && ac == WME_AC_VO);
	wifi_txq_finish(&q);
	CHECK(wifi_txq_enqueue(&q, &frames[8], WME_AC_VO) == 0);
	wifi_txq_flush(&q, &drain);
	CHECK(mbufq_len(&drain) == 8 && wifi_txq_take(&q, &ac) == NULL);
	printf("wifi_txq_test: AC mapping, EDCA, FIFO, weighted service, admission, retry and flush passed\n");
	return (0);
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

static moduledata_t test_module = { "wifi_txq_test", test_event, NULL };
DECLARE_MODULE(wifi_txq_test, test_module, SI_SUB_DRIVERS, SI_ORDER_ANY);
