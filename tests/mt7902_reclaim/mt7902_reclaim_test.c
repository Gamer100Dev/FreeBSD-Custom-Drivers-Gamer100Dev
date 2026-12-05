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
