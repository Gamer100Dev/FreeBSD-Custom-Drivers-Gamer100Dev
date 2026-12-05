/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _WIFI_TXQ_H_
#define _WIFI_TXQ_H_

#include <sys/sysctl.h>

/*
 * Native net80211 TX queues. All operations run under the driver's mutex.
 * One consumer may hold a frame between take and finish/retry. It retains
 * its admission slot so a concurrent enqueue cannot displace a retry.
 */
struct wifi_txq {
	struct mbufq ac[WME_NUM_AC];
	uint64_t dequeued[WME_NUM_AC];
	unsigned int limit;
	unsigned int pending;
	unsigned int cursor;
};

static const uint8_t wifi_txq_order[] = {
	WME_AC_VO, WME_AC_VI, WME_AC_BE, WME_AC_VO, WME_AC_BK,
	WME_AC_VI, WME_AC_VO, WME_AC_BE, WME_AC_VI, WME_AC_VO
};

static inline void
wifi_txq_init(struct wifi_txq *q, unsigned int limit)
{
	for (int ac = 0; ac < WME_NUM_AC; ac++)
		mbufq_init(&q->ac[ac], limit);
	bzero(q->dequeued, sizeof(q->dequeued));
	q->limit = limit;
	q->pending = q->cursor = 0;
}

static inline int
wifi_txq_enqueue(struct wifi_txq *q, struct mbuf *m, unsigned int ac)
{
	unsigned int available, reserved;
	int error;

	if (ac >= WME_NUM_AC)
		return (EINVAL);
	available = q->limit - q->pending;
	/* Preserve one admission slot for each other empty category. */
	if (available < WME_NUM_AC) {
		reserved = 0;
		for (unsigned int i = 0; i < WME_NUM_AC; i++)
			if (i != ac && mbufq_empty(&q->ac[i]))
				reserved++;
		if (available <= reserved)
			return (ENOBUFS);
	}
	error = mbufq_enqueue(&q->ac[ac], m);
	if (error == 0)
		q->pending++;
	return (error);
}

static inline void
wifi_txq_advance(struct wifi_txq *q)
{
	q->cursor = (q->cursor + 1) % nitems(wifi_txq_order);
}

static inline struct mbuf *
wifi_txq_take(struct wifi_txq *q, unsigned int *ac)
{
	struct mbuf *m;

	if (q->pending == 0)
		return (NULL);
	for (unsigned int i = 0; i < nitems(wifi_txq_order); i++) {
		*ac = wifi_txq_order[q->cursor];
		m = mbufq_dequeue(&q->ac[*ac]);
		if (m != NULL)
			return (m);
		wifi_txq_advance(q);
	}
	return (NULL);
}

static inline void
wifi_txq_finish(struct wifi_txq *q)
{
	q->dequeued[wifi_txq_order[q->cursor]]++;
	q->pending--;
	wifi_txq_advance(q);
}

static inline void
wifi_txq_retry(struct wifi_txq *q, struct mbuf *m, unsigned int ac)
{
	mbufq_prepend(&q->ac[ac], m);
}

/* Caller stops the consumer first and completes the detached frames unlocked. */
static inline void
wifi_txq_flush(struct wifi_txq *q, struct mbufq *out)
{
	for (int ac = 0; ac < WME_NUM_AC; ac++)
		if (!mbufq_empty(&q->ac[ac]))
			mbufq_concat(out, &q->ac[ac]);
	q->pending = q->cursor = 0;
}
static inline int
wifi_txq_add_sysctls(device_t dev, struct wifi_txq *q)
{
	static const char *const names[WME_NUM_AC] = {
		[WME_AC_BK] = "tx_dequeued_bk", [WME_AC_BE] = "tx_dequeued_be",
		[WME_AC_VI] = "tx_dequeued_vi", [WME_AC_VO] = "tx_dequeued_vo"
	};

	for (int ac = 0; ac < WME_NUM_AC; ac++)
		if (SYSCTL_ADD_U64(device_get_sysctl_ctx(dev),
		    SYSCTL_CHILDREN(device_get_sysctl_tree(dev)), OID_AUTO,
		    names[ac], CTLFLAG_RD, &q->dequeued[ac], 0,
		    "Frames removed from this software TX queue for processing") == NULL)
			return (ENOMEM);
	return (0);
}
#endif
