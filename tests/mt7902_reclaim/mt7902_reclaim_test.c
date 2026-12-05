/* Exercise the native reclaim routine with FreeBSD amd64 bounce busdma. */
#include <sys/param.h>
#include <sys/kernel.h>
#include <sys/module.h>
#include <sys/malloc.h>
#include <sys/endian.h>
#include <sys/systm.h>
#include "if_mt7902_native.h"

static void
load_done(void *arg, bus_dma_segment_t *segs __unused, int nsegs, int error)
{
	*(int *)arg = error ? error : (nsegs == 1 ? 0 : EFBIG);
}

/*
 * Feed a TX_FREE for token 7 through one real RX worker. The existing
 * descriptor allocation doubles as the idle receive ring in this fixture.
 * The two DMA maps below back the notification and the outstanding payload.
 */
static int
check_completion(struct mt7902_softc *sc, bool data)
{
	struct mt7902_ring *tx = &sc->tx_data[0];
	struct mt7902_ring *rx = data ? &sc->rx_data : &sc->rx_event;
	struct mt7902_dma_buffer buffers[2] = { 0 };
	struct mt7902_dma_buffer *slot = &tx->buf[0];
	bus_dma_tag_t tag = tx->desc_tag;
	bus_dmamap_t map;
	void *packet, *payload;
	int error, load_error = 0;
	uint64_t before = sc->rx_event_tx_free_count;
	uint64_t data_before = sc->rx_data_tx_free;
	uint64_t txs_before = sc->rx_event_txs_records;

	error = bus_dmamem_alloc(tag, &packet, BUS_DMA_WAITOK | BUS_DMA_ZERO |
	    BUS_DMA_COHERENT, &map);
	if (error != 0)
		return (error);
	error = bus_dmamap_load(tag, map, packet, 40, load_done, &load_error,
	    BUS_DMA_NOWAIT);
	if (error == 0)
		error = load_error;
	if (error != 0)
		goto mem;
	error = bus_dmamap_create(tag, 0, &slot->tx_map);
	if (error != 0)
		goto packet_map;
	payload = malloc(64, M_DEVBUF, M_WAITOK | M_ZERO);
	error = bus_dmamap_load(tag, slot->tx_map, payload, 64, load_done,
	    &load_error, BUS_DMA_NOWAIT);
	if (error == 0)
		error = load_error;
	if (error != 0)
		goto payload_map;
	tx->tx_pkt_tag = tag;
	slot->tx_map_loaded = true;
	bus_dmamap_sync(tag, slot->tx_map, BUS_DMASYNC_PREWRITE);
	sc->tx_pending[7].active = true;
	sc->tx_pending[7].slot = 0;
	sc->tx_pending_count = 1;

	le32enc(packet, (6U << 27) | (1U << 16) | 12U);
	le32enc((uint8_t *)packet + 8, (7U << 16) | 1U);
	buffers[0].map = map;
	buffers[0].vaddr = packet;
	buffers[0].len = 40;
	rx->desc = tx->desc;
	rx->desc_tag = rx->buf_tag = tag;
	rx->desc_map = tx->desc_map;
	rx->buf = buffers;
	rx->ndesc = 2;
	rx->head = rx->queued = 1;
	rx->desc[0].control = htole32(MT7902_DMA_DESC_DONE |
	    (12U << MT7902_DMA_LEN_SHIFT));
	bus_dmamap_sync(tag, map, BUS_DMASYNC_PREREAD);
	bus_dmamap_sync(tag, rx->desc_map,
	    BUS_DMASYNC_PREREAD | BUS_DMASYNC_PREWRITE);
	if (data)
		mt7902_rx_task(sc, 1);
	else
		mt7902_event_task(sc, 1);
	if (rx->tail != 1 || sc->tx_pending[7].active || sc->tx_pending_count ||
	    slot->tx_map_loaded || sc->rx_event_tx_free_count != before + 1 ||
	    sc->rx_data_tx_free != data_before + (data ? 1 : 0))
		error = EIO;
	/* The worker rotated the same buffer into slot 1. Complete one TXS. */
	bzero(packet, 40);
	le32enc(packet, 40);
	rx->desc[1].control = htole32(MT7902_DMA_DESC_DONE |
	    (40U << MT7902_DMA_LEN_SHIFT));
	if (data)
		mt7902_rx_task(sc, 1);
	else
		mt7902_event_task(sc, 1);
	if (rx->tail != 0 || sc->rx_event_txs_records != txs_before + 1)
		error = EIO;
	printf("mt7902 %s ring TX_FREE test: pending=%ju error=%d\n",
	    data ? "data" : "event", (uintmax_t)sc->tx_pending_count, error);
	if (slot->tx_map_loaded) {
		bus_dmamap_sync(tag, slot->tx_map, BUS_DMASYNC_POSTWRITE);
		bus_dmamap_unload(tag, slot->tx_map);
		slot->tx_map_loaded = false;
	}
	bus_dmamap_sync(tag, map, BUS_DMASYNC_POSTREAD);
	bzero(rx, sizeof(*rx));
payload_map:
	free(payload, M_DEVBUF);
	bus_dmamap_destroy(tag, slot->tx_map);
packet_map:
	bus_dmamap_unload(tag, map);
mem:
	bus_dmamem_free(tag, packet, map);
	return (error);
}

static int
run_test(void)
{
	struct mt7902_softc *sc;
	struct mt7902_ring *ring;
	size_t size;
	int i, error, load_error;

	sc = malloc(sizeof(*sc), M_DEVBUF, M_WAITOK | M_ZERO);
	mtx_init(&sc->mtx, "reclaim test", NULL, MTX_DEF);
	ring = &sc->tx_data[0];
	ring->ndesc = MT7902_TX_RING_SIZE;
	size = ring->ndesc * sizeof(*ring->desc);
	error = bus_dma_tag_create(NULL, 16, 0, BUS_SPACE_MAXADDR_32BIT,
	    BUS_SPACE_MAXADDR, NULL, NULL, size, 1, size, 0, NULL, NULL,
	    &ring->desc_tag);
	if (error != 0)
		goto out;
	error = bus_dmamem_alloc(ring->desc_tag, (void **)&ring->desc,
	    BUS_DMA_WAITOK | BUS_DMA_ZERO | BUS_DMA_COHERENT, &ring->desc_map);
	if (error != 0)
		goto tag;
	load_error = 0;
	error = bus_dmamap_load(ring->desc_tag, ring->desc_map, ring->desc,
	    size, load_done, &load_error, BUS_DMA_NOWAIT);
	if (error == 0)
		error = load_error;
	if (error != 0)
		goto mem;
	ring->buf = malloc(ring->ndesc * sizeof(*ring->buf), M_DEVBUF,
	    M_WAITOK | M_ZERO);
	for (i = 0; i < ring->ndesc; i++)
		ring->desc[i].control = htole32(MT7902_DMA_DESC_DONE);
	/* Three batches cross the end of the ring twice. No device is attached. */
	for (i = 0; i < 3; i++) {
		ring->queued = ring->ndesc - 1;
		bus_dmamap_sync(ring->desc_tag, ring->desc_map,
		    BUS_DMASYNC_PREREAD | BUS_DMASYNC_PREWRITE);
		mt7902_tx_reclaim(sc);
		if (ring->queued != 0 || ring->tail != ring->ndesc - 1 - i) {
			error = EIO;
			break;
		}
	}
	printf("mt7902 reclaim test: NULL map=%d, reclaimed=%ju, queued=%d, error=%d\n",
	    ring->desc_map == NULL, (uintmax_t)sc->tx_dma_done_count,
	    ring->queued, error);
	if (error == 0)
		error = check_completion(sc, false);
	if (error == 0)
		error = check_completion(sc, true);
	free(ring->buf, M_DEVBUF);
	bus_dmamap_unload(ring->desc_tag, ring->desc_map);
mem:
	bus_dmamem_free(ring->desc_tag, ring->desc, ring->desc_map);
tag:
	bus_dma_tag_destroy(ring->desc_tag);
out:
	mtx_destroy(&sc->mtx);
	free(sc, M_DEVBUF);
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
	"mt7902_reclaim_test", test_event, NULL
};
DECLARE_MODULE(mt7902_reclaim_test, test_module, SI_SUB_DRIVERS, SI_ORDER_ANY);
MODULE_DEPEND(mt7902_reclaim_test, mt7902_native, 1, 1, 1);
