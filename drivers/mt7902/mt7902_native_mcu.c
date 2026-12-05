/*-
 * SPDX-License-Identifier: BSD-2-Clause
 * Copyright (c) 2026 Gamer100Dev
 *
 * MT7921/MT7902 Connac2 MCU command framing and firmware download over the
 * native PCI WFDMA rings. The packet layouts are ported from mt76's Connac2
 * MCU implementation; all transport, DMA ownership, and synchronization use
 * FreeBSD APIs.
 */
#include <sys/param.h>
#include <sys/bus.h>
#include <sys/endian.h>
#include <sys/errno.h>
#include <sys/kernel.h>
#include <sys/mbuf.h>
#include <sys/malloc.h>
#include <sys/mutex.h>
#include <sys/systm.h>
#include <dev/pci/pcivar.h>
#include <dev/pci/pcireg.h>

#include "if_mt7902_native.h"

#define MCU_TXD_SIZE	64
#define MCU_UNI_TXD_SIZE	48
#define MCU_HW_TXD_SIZE	32
#define MCU_TXD_PKT_TYPE	0xa0
#define MCU_TXD_SET	1
#define MCU_TXD_NA	3
#define MCU_S2D_HOST_WM	0
#define MCU_S2D_HOST_WA	2
#define MCU_TXQ_MCU	0x20
#define MCU_TXQ_FWDL	0x3e
#define MCU_PKT_FMT_CMD	2
#define MCU_HDR_FMT_CMD	1
#define MCU_FW_FEATURE_OVERRIDE	(1U << 5)
#define MCU_FW_FEATURE_NON_DL	(1U << 6)
#define MCU_FW_FEATURE_ENCRYPT	(1U << 0)
#define MCU_FW_FEATURE_KEY_IDX	(3U << 1)
#define MCU_FW_FEATURE_ENCRY_MODE	(1U << 4)
#define MCU_FW_START_OVERRIDE	(1U << 0)
#define MCU_FW_START_WA	(1U << 2)
#define MCU_FW_DL_ENCRYPT	(1U << 0)
#define MCU_FW_DL_RESET_SEC_IV	(1U << 3)
#define MCU_FW_DL_ENCRY_MODE	(1U << 6)
#define MCU_PATCH_SEM_GET	1
#define MCU_PATCH_SEM_RELEASE	0
#define MCU_PATCH_NOT_DL_SEM_FAIL	0
#define MCU_PATCH_IS_DL		1
#define MCU_PATCH_NOT_DL_SEM_SUCCESS	2
#define MCU_PATCH_REL_SEM_SUCCESS	3
#define MCU_PATCH_TYPE_MASK	0x0000ffffU
#define MCU_PATCH_TYPE_INFO	0x2
#define MCU_PATCH_SEC_ENC_MASK	0xff000000U
#define MCU_PATCH_SEC_ENC_PLAIN	0x00000000U
#define MCU_PATCH_SEC_ENC_AES	0x01000000U
#define MCU_PATCH_SEC_ENC_SCRAMBLE	0x02000000U
#define MCU_FW_CMD_MAX	4096
#define MCU_UNI_CMD_OPT_ACK	(1U << 0)
#define MCU_UNI_CMD_OPT_UNI	(1U << 1)
#define MCU_UNI_CMD_OPT_SET	(1U << 2)
#define MCU_UNI_EVENT_RESULT	0x01
#define MCU_CMD_TIMEOUT_SEC	20

/* MT_TOP_MISC2_FW_STATE: power-on and N9-running bits. */
#define MCU_FW_STATE_PWR_ON	(1U << 0)
#define MCU_FW_STATE_N9_ON	(1U << 1)
#define MCU_FW_STATE_N9_READY	(MCU_FW_STATE_PWR_ON | MCU_FW_STATE_N9_ON)

struct mt7902_mcu_tx_header {
	uint32_t txd[8];
	uint16_t len;
	uint16_t pq_id;
	uint8_t cid;
	uint8_t pkt_type;
	uint8_t set_query;
	uint8_t seq;
	uint8_t uc_d2b0_rev;
	uint8_t ext_cid;
	uint8_t s2d_index;
	uint8_t ext_cid_ack;
	uint32_t reserved[5];
} __packed __aligned(4);

struct mt7902_mcu_uni_header {
	uint32_t txd[8];
	uint16_t len;
	uint16_t cid;
	uint8_t reserved;
	uint8_t pkt_type;
	uint8_t frag_n;
	uint8_t seq;
	uint16_t checksum;
	uint8_t s2d_index;
	uint8_t option;
	uint8_t reserved2[4];
} __packed __aligned(4);

struct mt7902_fw_dl_request {
	uint32_t addr;
	uint32_t len;
	uint32_t mode;
} __packed;

struct mt7902_fw_start_request {
	uint32_t option;
	uint32_t addr;
} __packed;

struct mt7902_patch_sem_request {
	uint32_t operation;
} __packed;

struct mt7902_patch_finish_request {
	uint8_t check_crc;
	uint8_t reserved[3];
} __packed;

struct mt7902_eeprom_request {
	uint32_t addr;
} __packed;

struct mt7902_eeprom_response {
	uint32_t addr;
	uint32_t valid;
	uint8_t data[16];
} __packed;

static int
mt7902_tx_submit(struct mt7902_softc *sc, struct mt7902_ring *ring,
	const void *data, size_t len)
{
	struct mt7902_dma_desc *desc;
	struct mt7902_dma_buffer *buf;
	int idx, next, retry;
	uint32_t control;

	if (len == 0 || len > ring->buf[0].len || len > MT7902_DMA_LEN_MASK)
		return (EINVAL);
	mtx_lock(&sc->mtx);
	if (sc->dying || sc->irq_quiescing) {
		mtx_unlock(&sc->mtx);
		return (ENXIO);
	}
	if (ring->queued >= ring->ndesc - 1) {
		mtx_unlock(&sc->mtx);
		return (EBUSY);
	}
	idx = ring->head;
	next = (idx + 1) % ring->ndesc;
	desc = &ring->desc[idx];
	buf = &ring->buf[idx];
	control = le32toh(desc->control);
	if ((control & MT7902_DMA_DESC_DONE) == 0) {
		mtx_unlock(&sc->mtx);
		return (EBUSY);
	}
	memcpy(buf->vaddr, data, len);
	bus_dmamap_sync(ring->buf_tag, buf->map, BUS_DMASYNC_PREWRITE);
	desc->buf0 = htole32((uint32_t)buf->paddr);
	desc->buf1 = 0;
	desc->info = 0;
	desc->control = htole32(((uint32_t)len << MT7902_DMA_LEN_SHIFT) |
	    MT7902_DMA_DESC_LAST);
	bus_dmamap_sync(ring->desc_tag, ring->desc_map,
	    BUS_DMASYNC_PREWRITE | BUS_DMASYNC_PREREAD);
	ring->head = next;
	ring->queued++;
	mt7902_write(sc, ring->reg_base + 0x8, next);
	mtx_unlock(&sc->mtx);

	for (retry = 0; retry < 10000; retry++) {
		bus_dmamap_sync(ring->desc_tag, ring->desc_map,
		    BUS_DMASYNC_POSTREAD | BUS_DMASYNC_POSTWRITE);
		control = le32toh(desc->control);
		if (control & MT7902_DMA_DESC_DONE)
			break;
		/* The descriptor is still device-owned; rearm before polling again. */
		bus_dmamap_sync(ring->desc_tag, ring->desc_map,
		    BUS_DMASYNC_PREREAD | BUS_DMASYNC_PREWRITE);
		DELAY(10);
	}
	if (retry == 10000) {
		device_printf(sc->dev,
		    "WFDMA TX ring %u timeout: desc[%d]=0x%08x dma=%u tx=%u ring=%08x/%08x/%08x/%08x\n",
		    ring->hw_qid, idx, le32toh(desc->control),
		    mt7902_read(sc, MT7902_REG_WFDMA_GLO_CFG),
		    mt7902_read(sc, MT7902_REG_WFDMA_INT_STA),
		    mt7902_read(sc, ring->reg_base),
		    mt7902_read(sc, ring->reg_base + 4),
		    mt7902_read(sc, ring->reg_base + 8),
		    mt7902_read(sc, ring->reg_base + 12));
		return (ETIMEDOUT);
	}

	bus_dmamap_sync(ring->buf_tag, buf->map,
	    BUS_DMASYNC_POSTWRITE | BUS_DMASYNC_PREREAD);
	mtx_lock(&sc->mtx);
	desc->control = htole32(MT7902_DMA_DESC_DONE);
	bus_dmamap_sync(ring->desc_tag, ring->desc_map,
	    BUS_DMASYNC_PREWRITE | BUS_DMASYNC_PREREAD);
	ring->tail = (idx + 1) % ring->ndesc;
	if (ring->queued > 0)
		ring->queued--;
	mtx_unlock(&sc->mtx);
	return (0);
}

static int
mt7902_mcu_command(struct mt7902_softc *sc, uint32_t command,
	const void *payload, size_t len, bool wait_response, void *response,
	size_t *response_len)
{
	struct mt7902_mcu_tx_header header;
	struct mt7902_ring *ring;
	uint8_t *packet;
	size_t packet_len, header_len, copy_len;
	uint8_t seq;
	uint32_t *txd;
	uint8_t cmd, ext, set_query, s2d;
	int error, deadline, remaining;
	bool uni;

	if (sc == NULL || (len != 0 && payload == NULL) || len > MCU_FW_CMD_MAX)
		return (EINVAL);
	cmd = command & MT7902_MCU_ID_MASK;
	ext = (command & MT7902_MCU_EXT_MASK) >> 8;
	uni = (command & MT7902_MCU_UNI_BIT) != 0;
	if (!uni && cmd == MT7902_MCU_CMD_FW_SCATTER) {
		ring = &sc->tx_fwdl;
		return (mt7902_tx_submit(sc, ring, payload, len));
	}

	header_len = uni ? sizeof(struct mt7902_mcu_uni_header) : sizeof(header);
	packet_len = header_len + len;
	if (packet_len > sc->tx_mcu.buf[0].len)
		return (EMSGSIZE);
	packet = malloc(packet_len, M_DEVBUF, M_WAITOK | M_ZERO);
	txd = (uint32_t *)packet;
	/* The firmware has one response mailbox; serialize response waiters. */
	if (wait_response)
		sx_xlock(&sc->mcu_sx);
	mtx_lock(&sc->mtx);
	if (sc->dying || sc->irq_quiescing) {
		mtx_unlock(&sc->mtx);
		if (wait_response)
			sx_xunlock(&sc->mcu_sx);
		free(packet, M_DEVBUF);
		return (ENXIO);
	}
	seq = (++sc->mcu_seq) & 0x0f;
	if (seq == 0)
		seq = (++sc->mcu_seq) & 0x0f;
	if (wait_response) {
		sc->mcu_wait_seq = seq;
		sc->mcu_wait_cmd = cmd;
		sc->mcu_wait_uni = uni;
		sc->mcu_response_eid = 0;
		sc->mcu_waiting = 1;
		sc->mcu_error = EINPROGRESS;
		sc->mcu_response_len = 0;
	}
	mtx_unlock(&sc->mtx);

	txd[0] = htole32((uint32_t)packet_len |
	    ((uint32_t)MCU_PKT_FMT_CMD << 23) |
	    ((uint32_t)MCU_TXQ_MCU << 25));
	txd[1] = htole32((1U << 31) | ((uint32_t)MCU_HDR_FMT_CMD << 16));
	s2d = (command & (1U << 19)) != 0 ? MCU_S2D_HOST_WA : MCU_S2D_HOST_WM;
	if (uni) {
		struct mt7902_mcu_uni_header *uh;

		uh = (struct mt7902_mcu_uni_header *)packet;
		uh->len = htole16((uint16_t)(packet_len - MCU_HW_TXD_SIZE));
		uh->cid = htole16(cmd);
		uh->pkt_type = MCU_TXD_PKT_TYPE;
		uh->seq = seq;
		uh->s2d_index = s2d;
		/* mt76_connac2_mcu_fill_message() always requests UNI_CMD_RESULT.
		 * wait_response controls only whether the host waits for that ACK.
		 */
		uh->option = MCU_UNI_CMD_OPT_ACK | MCU_UNI_CMD_OPT_UNI |
		    MCU_UNI_CMD_OPT_SET;
	} else {
		bzero(&header, sizeof(header));
		header.txd[0] = txd[0];
		header.txd[1] = txd[1];
		header.len = htole16((uint16_t)(packet_len - MCU_HW_TXD_SIZE));
		header.pq_id = htole16((uint16_t)((1U << 15) | (MCU_TXQ_MCU << 10)));
		header.cid = cmd;
		header.pkt_type = MCU_TXD_PKT_TYPE;
		if (ext != 0 || (command & MT7902_MCU_CE_BIT) != 0) {
			set_query = (command & MT7902_MCU_QUERY_BIT) != 0 ? 0 : 1;
			header.set_query = set_query;
			header.ext_cid = ext;
			header.ext_cid_ack = ext != 0;
		} else {
			header.set_query = MCU_TXD_NA;
		}
		header.seq = seq;
		header.s2d_index = s2d;
		memcpy(packet, &header, sizeof(header));
	}
	if (len != 0)
		memcpy(packet + header_len, payload, len);
	ring = &sc->tx_mcu;
	error = mt7902_tx_submit(sc, ring, packet, packet_len);
	free(packet, M_DEVBUF);
	if (error != 0) {
		if (wait_response) {
			mtx_lock(&sc->mtx);
			sc->mcu_waiting = 0;
			mtx_unlock(&sc->mtx);
			sx_xunlock(&sc->mcu_sx);
		}
		return (error);
	}
	if (!wait_response)
		return (0);

	mtx_lock(&sc->mtx);
	deadline = ticks + MCU_CMD_TIMEOUT_SEC * hz;
	while (sc->mcu_waiting) {
		remaining = deadline - ticks;
		if (remaining <= 0)
			break;
		error = cv_timedwait(&sc->mcu_cv, &sc->mtx, remaining);
		if (error == EWOULDBLOCK)
			break;
		if (error != 0)
			break;
	}
	if (sc->mcu_waiting) {
		device_printf(sc->dev,
		    "MCU cmd 0x%02x seq %u timeout: irq=%08x seen=%08x/%ju rxev=%ju rx0=%08x/%08x/%08x/%08x rx0desc=%08x tx15=%08x/%08x/%08x/%08x int_en=%08x misc=%08x\n",
		    cmd, seq, mt7902_read(sc, MT7902_REG_WFDMA_INT_STA),
		    sc->irq_last_status, (uintmax_t)sc->irq_count,
		    (uintmax_t)sc->rx_event_count,
		    mt7902_read(sc, sc->rx_event.reg_base),
		    mt7902_read(sc, sc->rx_event.reg_base + 4),
		    mt7902_read(sc, sc->rx_event.reg_base + 0x8),
		    mt7902_read(sc, sc->rx_event.reg_base + 0xc),
		    le32toh(sc->rx_event.desc[sc->rx_event.tail].control),
		    mt7902_read(sc, sc->tx_mcu.reg_base),
		    mt7902_read(sc, sc->tx_mcu.reg_base + 4),
		    mt7902_read(sc, sc->tx_mcu.reg_base + 8),
		    mt7902_read(sc, sc->tx_mcu.reg_base + 0xc),
		    mt7902_read(sc, MT7902_REG_WFDMA_INT_EN),
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC));
		sc->mcu_waiting = 0;
		error = ETIMEDOUT;
	} else {
		error = sc->mcu_error;
	}
	if (error == 0 && response_len != NULL) {
		copy_len = MIN(*response_len, sc->mcu_response_len);
		if (response != NULL && copy_len != 0)
			memcpy(response, sc->mcu_response, copy_len);
		*response_len = sc->mcu_response_len;
	}
	if (error == 0 && uni) {
		uint32_t fw_status;

		fw_status = 0;
		if (sc->mcu_response_eid != MCU_UNI_EVENT_RESULT ||
		    sc->mcu_response_len < 8) {
			device_printf(sc->dev,
			    "MCU UNI cmd 0x%02x seq %u malformed result: eid=%02x len=%ju\n",
			    cmd, seq, sc->mcu_response_eid,
			    (uintmax_t)sc->mcu_response_len);
			error = EPROTO;
		} else {
			fw_status = le32dec(sc->mcu_response + 4);
			if (sc->mcu_response[0] != cmd || fw_status != 0) {
				device_printf(sc->dev,
				    "MCU UNI cmd 0x%02x seq %u rejected: result_cid=%02x firmware_status=0x%08x\n",
				    cmd, seq, sc->mcu_response[0], fw_status);
				error = EIO;
			}
		}
	}
	mtx_unlock(&sc->mtx);
	sx_xunlock(&sc->mcu_sx);
	return (error);
}

/* Pin the command rings through descriptor polling and timeout diagnostics. */
static int
mt7902_mcu_send_core(struct mt7902_softc *sc, uint32_t command,
    const void *payload, size_t len, bool wait_response, void *response,
    size_t *response_len)
{
	int error;

	if (sc == NULL)
		return (EINVAL);
	mtx_lock(&sc->mtx);
	if (sc->dying || sc->irq_quiescing) {
		mtx_unlock(&sc->mtx);
		return (ENXIO);
	}
	sc->mcu_users++;
	mtx_unlock(&sc->mtx);
	error = mt7902_mcu_command(sc, command, payload, len, wait_response,
	    response, response_len);
	mtx_lock(&sc->mtx);
	if (--sc->mcu_users == 0 && sc->irq_quiescing)
		cv_broadcast(&sc->mcu_cv);
	mtx_unlock(&sc->mtx);
	return (error);
}

int
mt7902_mcu_send(struct mt7902_softc *sc, uint8_t cmd, uint8_t ext,
	const void *payload, size_t len, bool wait_response)
{
	uint32_t command;

	command = cmd | ((uint32_t)ext << 8);
	return (mt7902_mcu_send_core(sc, command, payload, len,
	    wait_response, NULL, NULL));
}

int
mt7902_mcu_send_cmd(struct mt7902_softc *sc, uint32_t command,
	const void *payload, size_t len, bool wait_response)
{
	return (mt7902_mcu_send_core(sc, command, payload, len,
	    wait_response, NULL, NULL));
}

int
mt7902_mcu_send_response(struct mt7902_softc *sc, uint32_t command,
	const void *payload, size_t len, void *response, size_t *response_len)
{
	if (response_len == NULL)
		return (EINVAL);
	return (mt7902_mcu_send_core(sc, command, payload, len, true,
	    response, response_len));
}

static int
mt7902_mcu_download_init(struct mt7902_softc *sc, uint32_t addr,
	uint32_t len, uint32_t mode)
{
	struct mt7902_fw_dl_request req;
	uint8_t cmd;

	req.addr = htole32(addr);
	req.len = htole32(len);
	req.mode = htole32(mode | (1U << 31)); /* DL_MODE_NEED_RSP */
	cmd = addr == 0x200000 || addr == 0x900000 ?
	    MT7902_MCU_CMD_PATCH_START : MT7902_MCU_CMD_TARGET_ADDR;
	return (mt7902_mcu_send(sc, cmd, 0, &req, sizeof(req), true));
}

static int
mt7902_mcu_start_fw(struct mt7902_softc *sc, uint32_t addr, uint32_t option)
{
	struct mt7902_fw_start_request req;

	req.option = htole32(option);
	req.addr = htole32(addr);
	return (mt7902_mcu_send(sc, MT7902_MCU_CMD_FW_START, 0, &req,
	    sizeof(req), true));
}

static int
mt7902_mcu_send_scatter(struct mt7902_softc *sc, const uint8_t *data,
	size_t len)
{
	size_t chunk;
	int error;

	while (len != 0) {
		chunk = MIN(len, (size_t)MCU_FW_CMD_MAX);
		error = mt7902_mcu_send(sc, MT7902_MCU_CMD_FW_SCATTER, 0,
		    data, chunk, false);
		if (error != 0)
			return (error);
		data += chunk;
		len -= chunk;
	}
	return (0);
}

static int
mt7902_mcu_load_patch(struct mt7902_softc *sc)
{
	struct mt7902_patch_sem_request sem;
	struct mt7902_patch_finish_request finish;
	struct mt7902_fw_image *image;
	struct mt7902_fw_region *region;
	uint32_t mode, enc, i;
	int error, sem_status;

	image = &sc->fw_patch;
	sem.operation = htole32(MCU_PATCH_SEM_GET);
	sem_status = mt7902_mcu_send(sc, MT7902_MCU_CMD_PATCH_SEM, 0,
	    &sem, sizeof(sem), true);
	switch (sem_status) {
	case MCU_PATCH_IS_DL:
		device_printf(sc->dev, "patch semaphore reports firmware already loaded\n");
		return (0);
	case MCU_PATCH_NOT_DL_SEM_SUCCESS:
		break;
	case MCU_PATCH_NOT_DL_SEM_FAIL:
	default:
		device_printf(sc->dev,
		    "patch semaphore acquisition failed (status=%d)\n",
		    sem_status);
		return (sem_status == 0 ? EAGAIN : sem_status);
	}
	error = 0;
	for (i = 0; i < image->nregion; i++) {
		region = &image->region[i];
		enc = region->sec & MCU_PATCH_SEC_ENC_MASK;
		mode = 1U << 31;
		switch (enc) {
		case MCU_PATCH_SEC_ENC_PLAIN:
			break;
		case MCU_PATCH_SEC_ENC_AES:
			mode |= (1U << 0) | (1U << 3) |
			    (((region->sec >> 24) & 0xff) << 1);
			break;
		case MCU_PATCH_SEC_ENC_SCRAMBLE:
			mode |= (1U << 0) | (1U << 3) | (1U << 6);
			break;
		default:
			error = EINVAL;
			goto release_sem;
		}
		if ((region->feature & MCU_PATCH_TYPE_MASK) != MCU_PATCH_TYPE_INFO) {
			error = EINVAL;
			goto release_sem;
		}
		error = mt7902_mcu_download_init(sc, region->addr,
		    (uint32_t)region->len, mode);
		if (error != 0)
			goto release_sem;
		error = mt7902_mcu_send_scatter(sc, region->data, region->len);
		if (error != 0)
			goto release_sem;
	}
	bzero(&finish, sizeof(finish));
	error = mt7902_mcu_send(sc, MT7902_MCU_CMD_PATCH_FINISH, 0,
	    &finish, sizeof(finish), true);
release_sem:
	sem.operation = htole32(MCU_PATCH_SEM_RELEASE);
	sem_status = mt7902_mcu_send(sc, MT7902_MCU_CMD_PATCH_SEM, 0,
	    &sem, sizeof(sem), true);
	if (sem_status != MCU_PATCH_REL_SEM_SUCCESS && error == 0) {
		device_printf(sc->dev,
		    "patch semaphore release failed (status=%d)\n", sem_status);
		error = sem_status == 0 ? EAGAIN : sem_status;
	}
	return (error);
}

static int
mt7902_mcu_load_wm(struct mt7902_softc *sc)
{
	struct mt7902_fw_image *image;
	struct mt7902_fw_region *region;
	uint32_t i, offset, option, mode;
	int error;

	image = &sc->fw_wm;
	offset = 0;
	option = 0;
	for (i = 0; i < image->nregion; i++) {
		region = &image->region[i];
		if ((region->feature & MCU_FW_FEATURE_NON_DL) == 0) {
			mode = region->feature & MCU_FW_FEATURE_KEY_IDX;
			if (region->feature & MCU_FW_FEATURE_ENCRYPT)
				mode |= MCU_FW_DL_ENCRYPT |
				    MCU_FW_DL_RESET_SEC_IV;
			if (region->feature & MCU_FW_FEATURE_ENCRY_MODE)
				mode |= MCU_FW_DL_ENCRY_MODE;
			error = mt7902_mcu_download_init(sc, region->addr,
			    region->len, mode);
			if (error != 0)
				return (error);
			error = mt7902_mcu_send_scatter(sc, region->data, region->len);
			if (error != 0)
				return (error);
		}
		if (region->feature & MCU_FW_FEATURE_OVERRIDE)
			option |= MCU_FW_START_OVERRIDE;
		offset += region->len;
	}
	(void)offset;
	error = mt7902_mcu_start_fw(sc, image->override_addr, option);
	if (error != 0)
		return (error);
	error = mt7902_wait(sc, MT7902_REG_CONN_ON_MISC,
	    MCU_FW_STATE_N9_READY, MCU_FW_STATE_N9_READY, 1500000);
	if (error != 0)
		device_printf(sc->dev,
		    "firmware N9 ready timeout (misc=%08x expected=%08x)\n",
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC),
		    MCU_FW_STATE_N9_READY);
	return (error);
}

static int
mt7902_pci_power_on(struct mt7902_softc *sc)
{
	int cap, error;
	uint16_t linkctl, linksta;

	/* Connac2 PCIe ownership handshake from mt7921e_mcu_fw_pmctrl() and
	 * mt7921e_driver_own(). The firmware/driver ownership request bits are
	 * write-one commands; bit 2 reports the synchronized owner.
	 */
	if (pci_find_cap(sc->dev, PCIY_EXPRESS, &cap) == 0) {
		linkctl = pci_read_config(sc->dev, cap + PCIER_LINK_CTL, 2);
		linksta = pci_read_config(sc->dev, cap + PCIER_LINK_STA, 2);
		device_printf(sc->dev,
		    "PCIe link ctl=%04x status=%04x ASPM=%u speed=%u width=x%u\n",
		    linkctl, linksta, linkctl & PCIEM_LINK_CTL_ASPMC,
		    linksta & PCIEM_LINK_STA_SPEED,
		    (linksta & PCIEM_LINK_STA_WIDTH) >> 4);
	}
	mt7902_write(sc, MT7902_REG_CONN_ON_LPCTL, 1U << 0);
	error = mt7902_wait(sc, MT7902_REG_CONN_ON_LPCTL, 1U << 2,
	    1U << 2, 50000);
	if (error != 0) {
		device_printf(sc->dev,
		    "FW ownership request failed (LPCTL=%08x MISC=%08x)\n",
		    mt7902_read(sc, MT7902_REG_CONN_ON_LPCTL),
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC));
		return (error);
	}
	device_printf(sc->dev, "FW ownership synchronized (LPCTL=%08x)\n",
	    mt7902_read(sc, MT7902_REG_CONN_ON_LPCTL));
	mt7902_write(sc, MT7902_REG_CONN_ON_LPCTL, 1U << 1);
	error = mt7902_wait(sc, MT7902_REG_CONN_ON_LPCTL, 1U << 2, 0, 50000);
	if (error != 0) {
		device_printf(sc->dev,
		    "driver ownership request failed (LPCTL=%08x MISC=%08x)\n",
		    mt7902_read(sc, MT7902_REG_CONN_ON_LPCTL),
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC));
		return (error);
	}
	device_printf(sc->dev, "driver ownership synchronized (LPCTL=%08x)\n",
	    mt7902_read(sc, MT7902_REG_CONN_ON_LPCTL));
	/* mt792xe_mcu_drv_pmctrl() allows the ASPM transition to settle before
	 * touching WFSYS.  The host has L0s and L1 enabled on this endpoint.
	 */
	if (pci_find_cap(sc->dev, PCIY_EXPRESS, &cap) == 0 &&
	    (pci_read_config(sc->dev, cap + PCIER_LINK_CTL, 2) &
	    PCIEM_LINK_CTL_ASPMC) != 0) {
		DELAY(2500);
		device_printf(sc->dev, "ASPM ownership settle delay applied\n");
	}

	/* PCI attach performs this WFSYS reset before DMA and MCU firmware. */
	device_printf(sc->dev, "WFSYS reset begin control=%08x misc=%08x\n",
	    mt7902_read(sc, MT7902_REG_WFSYS_RESET),
	    mt7902_read(sc, MT7902_REG_CONN_ON_MISC));
	mt7902_write(sc, MT7902_REG_WFSYS_RESET,
	    mt7902_read(sc, MT7902_REG_WFSYS_RESET) & ~MT7902_WFSYS_RESET_B);
	DELAY(50000);
	mt7902_write(sc, MT7902_REG_WFSYS_RESET,
	    mt7902_read(sc, MT7902_REG_WFSYS_RESET) | MT7902_WFSYS_RESET_B);
	error = mt7902_wait(sc, MT7902_REG_WFSYS_RESET,
	    MT7902_WFSYS_INIT_DONE, MT7902_WFSYS_INIT_DONE, 500000);
	if (error != 0)
		device_printf(sc->dev,
		    "WFSYS reset timed out (control=%08x misc=%08x)\n",
		    mt7902_read(sc, MT7902_REG_WFSYS_RESET),
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC));
	else
		device_printf(sc->dev,
		    "WFSYS reset complete control=%08x LPCTL=%08x misc=%08x\n",
		    mt7902_read(sc, MT7902_REG_WFSYS_RESET),
		    mt7902_read(sc, MT7902_REG_CONN_ON_LPCTL),
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC));
	return (error);
}

static int mt7902_mcu_set_eeprom_buffer_mode(struct mt7902_softc *);
static int mt7902_mac_init(struct mt7902_softc *);

static int
mt7902_mcu_get_nic_capability(struct mt7902_softc *sc)
{
	uint8_t *response;
	size_t response_len;
	int error;

	/*
	 * Connac2 GET_NIC_CAPAB responses are larger than the usual short MCU
	 * acknowledgements.  Allocate to the RX buffer limit: the event path
	 * must not truncate a valid multi-TLV capability response.
	 */
	response = malloc(MT7902_RX_BUF_SIZE, M_DEVBUF, M_WAITOK | M_ZERO);
	response_len = MT7902_RX_BUF_SIZE;
	error = mt7902_mcu_send_response(sc, MT7902_MCU_CE_CMD(0x8a),
	    NULL, 0, response, &response_len);
	if (error != 0)
		goto out;
	if (mt7902_nic_caps_parse(response, response_len, &sc->nic_caps) != 0) {
		device_printf(sc->dev,
		    "GET_NIC_CAPAB parse failed (response length %ju bytes)\n",
		    (uintmax_t)response_len);
		error = EPROTO;
		goto out;
	}

	device_printf(sc->dev,
	    "NIC capabilities: HT=%u VHT=%u HE=%u NSS=%u max_bw=%u "
	    "2GHz=%u 5GHz=%u 6GHz=%u LDPC(tx/rx)=%u/%u STBC(tx/rx)=%u/%u "
	    "hw_path=%02x\n",
	    sc->nic_caps.phy.ht, sc->nic_caps.phy.vht, sc->nic_caps.phy.he,
	    sc->nic_caps.phy.nss, sc->nic_caps.phy.max_bw,
	    sc->nic_caps.has_2ghz, sc->nic_caps.has_5ghz,
	    sc->nic_caps.has_6ghz, sc->nic_caps.phy.tx_ldpc,
	    sc->nic_caps.phy.rx_ldpc, sc->nic_caps.phy.tx_stbc,
	    sc->nic_caps.phy.rx_stbc, sc->nic_caps.phy.hw_path);
	error = 0;
out:
	free(response, M_DEVBUF);
	return (error);
}

int
mt7902_mcu_init(struct mt7902_softc *sc)
{
	int cap, error;
	uint16_t linkctl;

	/* mt7921e_mcu_init() reacquires driver ownership after the probe-time
	 * WFSYS reset.  The reset can restore firmware ownership.
	 */
	mt7902_write(sc, MT7902_REG_CONN_ON_LPCTL, 1U << 1);
	error = mt7902_wait(sc, MT7902_REG_CONN_ON_LPCTL, 1U << 2, 0,
	    50000);
	if (error != 0) {
		device_printf(sc->dev,
		    "post-reset driver ownership failed LPCTL=%08x misc=%08x\n",
		    mt7902_read(sc, MT7902_REG_CONN_ON_LPCTL),
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC));
		return (error);
	}
	device_printf(sc->dev,
	    "post-reset driver ownership synchronized LPCTL=%08x\n",
	    mt7902_read(sc, MT7902_REG_CONN_ON_LPCTL));
	if (pci_find_cap(sc->dev, PCIY_EXPRESS, &cap) == 0) {
		linkctl = pci_read_config(sc->dev, cap + PCIER_LINK_CTL, 2);
		if (linkctl & PCIEM_LINK_CTL_ASPMC)
			DELAY(2500);
	}

	/* Match mt7921 __mt7921_init_hardware(): force normal mode first. */
	mt7902_write(sc, MT7902_REG_SWDEF_MODE, 0);
	mt7902_write(sc, MT7902_REG_PCIE_MAC_INT_ENABLE, 0xff);
	mt7902_write(sc, MT7902_REG_PCIE_PM,
	    mt7902_read(sc, MT7902_REG_PCIE_PM) | MT7902_PCIE_PM_L0S_DIS);
	/* mt792x_load_firmware() restarts the ROM MCU before testing its state. */
	{
		struct {
			uint8_t power_mode;
			uint8_t reserved[3];
		} __packed restart;

		bzero(&restart, sizeof(restart));
		restart.power_mode = 1;
		error = mt7902_mcu_send(sc, MT7902_MCU_CMD_NIC_POWER, 0,
		    &restart, sizeof(restart), false);
		if (error != 0)
			return (error);
	}
	error = mt7902_wait(sc, MT7902_REG_CONN_ON_MISC,
	    MCU_FW_STATE_PWR_ON, MCU_FW_STATE_PWR_ON, 1000000);
	if (error != 0) {
		device_printf(sc->dev,
		    "firmware power-on state not ready before patch (misc 0x%08x, %d)\n",
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC), error);
		return (error);
	}
	error = mt7902_mcu_load_patch(sc);
	if (error != 0) {
		device_printf(sc->dev, "MCU patch download failed: %d\n", error);
		return (error);
	}
	error = mt7902_mcu_load_wm(sc);
	if (error != 0) {
		device_printf(sc->dev, "WM firmware download failed: %d\n", error);
		return (error);
	}
	error = mt7902_mcu_set_eeprom_buffer_mode(sc);
	if (error != 0) {
		device_printf(sc->dev,
		    "EEPROM buffer-mode initialization failed: %d\n", error);
		return (error);
	}
	error = mt7902_mcu_get_nic_capability(sc);
	if (error != 0) {
		device_printf(sc->dev,
		    "GET_NIC_CAPAB failed or returned malformed data: %d\n",
		    error);
		return (error);
	}
	error = mt7902_mac_init(sc);
	if (error != 0)
		return (error);
	device_printf(sc->dev, "MT7902 WM firmware entered operational state\n");
	return (0);
}

/*
 * Match mt7921_mcu_set_eeprom(): switch the firmware's EEPROM view to the
 * complete efuse image before the MAC is initialized.
 */
static int
mt7902_mcu_set_eeprom_buffer_mode(struct mt7902_softc *sc)
{
	struct {
		uint8_t buffer_mode;
		uint8_t format;
		uint16_t len;
	} __packed req;

	bzero(&req, sizeof(req));
	req.buffer_mode = 0; /* EE_MODE_EFUSE */
	req.format = 1;      /* EE_FORMAT_WHOLE */
	return (mt7902_mcu_send_cmd(sc, MT7902_MCU_EXT_CMD(0x21),
	    &req, sizeof(req), true));
}

/*
 * Route Connac2 management, control, bypass and hardware-dropped RX frames
 * to the host interface. MAC_INIT_CTRL can reinitialize MDP routing after
 * the initial firmware boot, so this operation is also called immediately
 * after the radio MAC is enabled.
 */
int
mt7902_mac_rx_route_init(struct mt7902_softc *sc)
{
	static const bus_size_t mdp_bnrcfr0[] = {
		0x820cd070, /* MT_MDP_BNRCFR0(0) */
		0x820cd170  /* MT_MDP_BNRCFR0(1) */
	};
	static const bus_size_t mdp_bnrcfr1[] = {
		0x820cd074, /* MT_MDP_BNRCFR1(0) */
		0x820cd174  /* MT_MDP_BNRCFR1(1) */
	};
	const uint32_t bnrcfr0_route_mask =
	    (3U << 4) | (3U << 6) | (3U << 8);
	const uint32_t bnrcfr1_route_mask =
	    (3U << 22) | (3U << 27) | (3U << 29);
	uint32_t bnrcfr0[2], bnrcfr1[2], dcr0, value;
	unsigned int band;

	if (sc == NULL || sc->mem == NULL)
		return (EINVAL);

	/*
	 * MAC_INIT_CTRL / SET_RX_PATH can reinitialize MAC receive state.
	 * Keep the hardware de-aggregation and RX header-translation enables
	 * in sync with upstream mt7921_mac_init() whenever host routing is
	 * reasserted after radio start.
	 */
	dcr0 = mt7902_read(sc, 0x820cd000); /* MT_MDP_DCR0 */
	dcr0 |= (1U << 15) | (1U << 19);
	mt7902_write(sc, 0x820cd000, dcr0);
	dcr0 = mt7902_read(sc, 0x820cd000);

	for (band = 0; band < nitems(mdp_bnrcfr0); band++) {
		/* MT_MDP_TO_HIF is encoded as zero in these routing fields. */
		value = mt7902_read(sc, mdp_bnrcfr0[band]);
		value &= ~bnrcfr0_route_mask;
		mt7902_write(sc, mdp_bnrcfr0[band], value);
		bnrcfr0[band] = mt7902_read(sc, mdp_bnrcfr0[band]);

		value = mt7902_read(sc, mdp_bnrcfr1[band]);
		value &= ~bnrcfr1_route_mask;
		mt7902_write(sc, mdp_bnrcfr1[band], value);
		bnrcfr1[band] = mt7902_read(sc, mdp_bnrcfr1[band]);
	}

	device_printf(sc->dev,
	    "MAC RX policy: DCR0=%08x BNRCFR0=%08x/%08x BNRCFR1=%08x/%08x\n",
	    dcr0, bnrcfr0[0], bnrcfr0[1], bnrcfr1[0], bnrcfr1[1]);
	return (0);
}

/*
 * Update one Connac2 WTBL entry.  mt7921_mac_wtbl_update() uses this
 * register operation to clear the per-entry admission counters and waits
 * for the hardware BUSY bit to clear before the entry can be used.
 */
int
mt7902_mac_wtbl_update(struct mt7902_softc *sc, unsigned int idx,
    uint32_t operation)
{
	uint32_t value;
	unsigned int retry;

	if (idx >= MT7902_WTBL_SIZE)
		return (EINVAL);

	value = mt7902_read(sc, MT7902_REG_WTBL_UPDATE);
	value &= ~(MT7902_WTBL_UPDATE_WLAN_IDX_MASK |
	    MT7902_WTBL_UPDATE_BUSY);
	value |= idx & MT7902_WTBL_UPDATE_WLAN_IDX_MASK;
	value |= operation;
	mt7902_write(sc, MT7902_REG_WTBL_UPDATE, value);

	for (retry = 0; retry < 500; retry++) {
		if ((mt7902_read(sc, MT7902_REG_WTBL_UPDATE) &
		    MT7902_WTBL_UPDATE_BUSY) == 0)
			return (0);
		DELAY(10);
	}

	device_printf(sc->dev,
	    "WTBL update timed out: index=%u operation=%08x register=%08x\n",
	    idx, operation, mt7902_read(sc, MT7902_REG_WTBL_UPDATE));
	return (ETIMEDOUT);
}

/*
 * Match the receive-critical part of mt7921_mac_init().  The MDP and both
 * per-band DMA receive-length fields must be configured after firmware
 * download; otherwise the MCU/event path can run while normal RX is blocked.
 */
static int
mt7902_mac_init(struct mt7902_softc *sc)
{
	static const bus_size_t tmac_ctcr0[] = {
		0x820e40f4, /* MT_TMAC_CTCR0(0) */
		0x820f40f4  /* MT_TMAC_CTCR0(1) */
	};
	static const bus_size_t rmac_mib_time0[] = {
		0x820e53c4, /* MT_WF_RMAC_MIB_TIME0(0) */
		0x820f53c4  /* MT_WF_RMAC_MIB_TIME0(1) */
	};
	static const bus_size_t rmac_mib_airtime0[] = {
		0x820e5380, /* MT_WF_RMAC_MIB_AIRTIME0(0) */
		0x820f5380  /* MT_WF_RMAC_MIB_AIRTIME0(1) */
	};
	static const bus_size_t mib_scr1[] = {
		0x820ed004, /* MT_MIB_SCR1(0) */
		0x820fd004  /* MT_MIB_SCR1(1) */
	};
	static const bus_size_t wtbl_rscr[] = {
		0x820e9008, /* MT_WTBLOFF_TOP_RSCR(0) */
		0x820f9008  /* MT_WTBLOFF_TOP_RSCR(1) */
	};
	static const bus_size_t dma_dcr0[] = {
		0x820e7000, /* MT_DMA_DCR0(0) */
		0x820f7000  /* MT_DMA_DCR0(1) */
	};
	struct {
		uint8_t prot_idx;
		uint8_t band;
		uint8_t reserved[2];
		uint32_t len_thresh;
		uint32_t pkt_thresh;
	} __packed rts_req;
	const uint32_t max_rx_mask = 0x0000fff8; /* GENMASK(15, 3) */
	const uint32_t tmac_reftime_mask = 0x0000003f; /* GENMASK(5, 0) */
	const uint32_t tmac_ddlmt_enable = (1U << 17) | (1U << 18);
	const uint32_t rmac_mib_enable = 1U << 30;
	const uint32_t mib_duration_enable = (1U << 8) | (1U << 9);
	const uint32_t rscr_mode_mask = 3U << 30;
	const uint32_t rscr_param_mask = 3U << 24;
	uint32_t value;
	unsigned int band, idx;
	int error;

	value = mt7902_read(sc, 0x820cd004); /* MT_MDP_DCR1 */
	value = (value & ~max_rx_mask) | ((1536U << 3) & max_rx_mask);
	mt7902_write(sc, 0x820cd004, value);

	value = mt7902_read(sc, 0x820cd000); /* MT_MDP_DCR0 */
	/*
	 * Match upstream mt7921_mac_init(): enable hardware A-MSDU
	 * de-aggregation and RX header translation. Per-station WTBL
	 * no_rx_trans controls whether frames use the translated format.
	 */
	value |= (1U << 15) | (1U << 19);
	mt7902_write(sc, 0x820cd000, value);

	for (band = 0; band < nitems(dma_dcr0); band++) {
		value = mt7902_read(sc, dma_dcr0[band]);
		value = (value & ~max_rx_mask) |
		    ((1536U << 3) & max_rx_mask);
		value &= ~(1U << 23); /* Disable RXD group 5, as in mt76. */
		mt7902_write(sc, dma_dcr0[band], value);
	}

	/*
	 * Complete mt792x_mac_init_band() for both RF bands. The receive DMA
	 * length setup above is only one part of this sequence: TMAC delimiter
	 * handling, RMAC/MIB timing, and WTBL instantaneous-RCPI selection must
	 * also be initialized before the firmware starts using the MAC.
	 */
	for (band = 0; band < nitems(tmac_ctcr0); band++) {
		value = mt7902_read(sc, tmac_ctcr0[band]);
		value = (value & ~tmac_reftime_mask) | tmac_reftime_mask;
		value |= tmac_ddlmt_enable;
		mt7902_write(sc, tmac_ctcr0[band], value);

		value = mt7902_read(sc, rmac_mib_time0[band]);
		mt7902_write(sc, rmac_mib_time0[band], value | rmac_mib_enable);
		value = mt7902_read(sc, rmac_mib_airtime0[band]);
		mt7902_write(sc, rmac_mib_airtime0[band], value | rmac_mib_enable);

		value = mt7902_read(sc, mib_scr1[band]);
		mt7902_write(sc, mib_scr1[band], value | mib_duration_enable);

		/* RCPI mode 0, instantaneous signal selection parameter 3. */
		value = mt7902_read(sc, wtbl_rscr[band]);
		value &= ~(rscr_mode_mask | rscr_param_mask);
		value |= 3U << 24;
		mt7902_write(sc, wtbl_rscr[band], value);
	}

	/*
	 * Match upstream mt7921_mac_init(): initialize every WTBL entry's
	 * admission counters before the firmware uses WCID 0 for management/
	 * beacon traffic, WCID 19 for the station BSS, or WCID 1 for its peer.
	 * The MT7902 exposes the 20-entry MT792x WTBL layout.
	 */
	for (idx = 0; idx < MT7902_WTBL_SIZE; idx++) {
		error = mt7902_mac_wtbl_update(sc, idx,
		    MT7902_WTBL_UPDATE_ADM_COUNT_CLEAR);
		if (error != 0) {
			device_printf(sc->dev,
			    "WTBL initialization failed at WCID %u: %d\n",
			    idx, error);
			return (error);
		}
	}
	error = mt7902_mac_rx_route_init(sc);
	if (error != 0)
		return (error);

	/* Match mt76_connac_mcu_set_rts_thresh(..., 0x92b, band 0). */
	bzero(&rts_req, sizeof(rts_req));
	rts_req.prot_idx = 1;
	rts_req.band = 0;
	rts_req.len_thresh = htole32(0x92b);
	rts_req.pkt_thresh = htole32(0x2);
	error = mt7902_mcu_send_cmd(sc, MT7902_MCU_EXT_CMD(0x3e),
	    &rts_req, sizeof(rts_req), true);
	if (error != 0) {
		device_printf(sc->dev,
		    "MAC RTS protection threshold initialization failed: %d\n",
		    error);
		return (error);
	}
	device_printf(sc->dev,
	    "MAC RX initialized: MDP_DCR1=%08x DCR0=%08x "
	    "DMA_DCR0=%08x/%08x\n",
	    mt7902_read(sc, 0x820cd004), mt7902_read(sc, 0x820cd000),
	    mt7902_read(sc, dma_dcr0[0]), mt7902_read(sc, dma_dcr0[1]));
	return (0);
}

/*
 * Program the firmware regulatory channel domain before selecting the RX path.
 * Linux mt7921_start() performs SET_CHAN_DOMAIN between MAC_INIT_CTRL and
 * SET_RX_PATH.  The native FreeBSD port previously built a host-side channel
 * list but never sent the corresponding channel table to WM firmware.
 */
int
mt7902_mcu_set_channel_domain(struct mt7902_softc *sc)
{
	struct mt7902_chan_domain_hdr {
		uint8_t alpha2[4];
		uint8_t bw_2g;
		uint8_t bw_5g;
		uint8_t bw_6g;
		uint8_t pad;
		uint8_t n_2ch;
		uint8_t n_5ch;
		uint8_t n_6ch;
		uint8_t pad2;
	} __packed hdr;
	struct mt7902_chan_domain_entry {
		uint16_t hw_value;
		uint16_t pad;
		uint32_t flags;
	} __packed entry, *table;
	struct ieee80211_channel *chan;
	uint8_t *payload;
	size_t payload_len, nentries, j;
	uint32_t flags;
	int i, error;

	bzero(&hdr, sizeof(hdr));
	/*
	 * Keep firmware's channel policy aligned with net80211. Sending the
	 * world domain unconditionally can make firmware reject channels that
	 * the host has enabled for the selected country (notably 2.4 GHz
	 * channels 12/13 and regional 5 GHz channels).
	 */
	if (sc->ic.ic_regdomain.isocc[0] >= 'A' &&
	    sc->ic.ic_regdomain.isocc[0] <= 'Z' &&
	    sc->ic.ic_regdomain.isocc[1] >= 'A' &&
	    sc->ic.ic_regdomain.isocc[1] <= 'Z') {
		hdr.alpha2[0] = sc->ic.ic_regdomain.isocc[0];
		hdr.alpha2[1] = sc->ic.ic_regdomain.isocc[1];
	} else {
		hdr.alpha2[0] = '0';
		hdr.alpha2[1] = '0';
	}
	hdr.bw_2g = 0; /* 20/40 MHz */
	hdr.bw_5g = 3; /* 20/40/80/160 MHz */
	hdr.bw_6g = 3;

	payload_len = sizeof(hdr) +
	    (size_t)sc->ic.ic_nchans * sizeof(entry);
	payload = malloc(payload_len, M_DEVBUF, M_WAITOK | M_ZERO);
	if (payload == NULL)
		return (ENOMEM);
	table = (struct mt7902_chan_domain_entry *)(payload + sizeof(hdr));
	nentries = 0;

	/*
	 * FreeBSD net80211 stores multiple entries for one channel number:
	 * legacy, HT20/HT40 and VHT variants. Connac2 SET_CHAN_DOMAIN expects
	 * one regulatory record per channel, as cfg80211's sband channel
	 * arrays provide. Collapse duplicates and OR restrictions so a
	 * passive/DFS restriction on any variant is never lost.
	 */
	for (i = 0; i < sc->ic.ic_nchans; i++) {
		chan = &sc->ic.ic_channels[i];
		if (!IEEE80211_IS_CHAN_2GHZ(chan) &&
		    !IEEE80211_IS_CHAN_5GHZ(chan))
			continue;

		/*
		 * Connac channel flags use cfg80211 values, not FreeBSD's
		 * IEEE80211_CHAN_* bit positions. Translate only the
		 * regulatory restrictions needed by firmware.
		 */
		flags = 0;
		if (chan->ic_flags & IEEE80211_CHAN_PASSIVE)
			flags |= (1U << 1); /* IEEE80211_CHAN_NO_IR */
		if (chan->ic_flags & IEEE80211_CHAN_DFS)
			flags |= (1U << 3); /* IEEE80211_CHAN_RADAR */

		for (j = 0; j < nentries; j++) {
			if (le16toh(table[j].hw_value) == chan->ic_ieee)
				break;
		}
		if (j < nentries) {
			/* Preserve the strictest regulatory policy across variants. */
			table[j].flags = htole32(le32toh(table[j].flags) | flags);
			continue;
		}

		bzero(&entry, sizeof(entry));
		entry.hw_value = htole16(chan->ic_ieee);
		entry.flags = htole32(flags);
		table[nentries++] = entry;
		if (IEEE80211_IS_CHAN_2GHZ(chan))
			hdr.n_2ch++;
		else
			hdr.n_5ch++;
	}

	memcpy(payload, &hdr, sizeof(hdr));
	error = mt7902_mcu_send_cmd(sc, MT7902_MCU_CE_CMD(0x0f),
	    payload, sizeof(hdr) + nentries * sizeof(entry), false);
	free(payload, M_DEVBUF);
	if (error == 0)
		device_printf(sc->dev,
		    "firmware channel domain submitted: alpha2=%c%c 2g=%u 5g=%u 6g=%u\n",
		    hdr.alpha2[0], hdr.alpha2[1], hdr.n_2ch, hdr.n_5ch,
		    hdr.n_6ch);
	else
		device_printf(sc->dev,
		    "firmware channel domain submission failed: %d\n", error);
	return (error);
}

/*
 * Sample both Connac2 RMAC receive-filter banks.  These are direct MAC
 * registers, not the host-side MCU TX descriptor state.  The 1 ms settling
 * interval at each call site is diagnostic only; it is not an MCU ack.
 */
static void
mt7902_rxfilter_readback(struct mt7902_softc *sc, const char *stage)
{
	device_printf(sc->dev,
	    "RX RFCR readback stage=%s band0=%08x/%08x band1=%08x/%08x\n",
	    stage,
	    mt7902_read(sc, MT7902_REG_WF_RFCR(0)),
	    mt7902_read(sc, MT7902_REG_WF_RFCR1(0)),
	    mt7902_read(sc, MT7902_REG_WF_RFCR(1)),
	    mt7902_read(sc, MT7902_REG_WF_RFCR1(1)));
}

/*
 * Apply the Connac2 RMAC filter bits as well as the firmware SET_RX_FILTER
 * command. The MT7921 MCU command is retained for firmware state, but on
 * MT7902 the RFCR readback can retain DROP_A3_BSSID after FIF_OTHER_BSS was
 * submitted. That bit rejects beacons/probe responses from every other BSS.
 *
 * The mapping follows mt7915_configure_filter(): OTHER_BSS controls the
 * A3/TIM rejection group, FCSFAIL controls bad-FCS delivery, and CONTROL
 * controls the protected control-frame filters.
 */
static void
mt7902_mac_set_rxfilter(struct mt7902_softc *sc, uint32_t flags)
{
	const uint32_t drop_stbc_multi = 1U << 0;
	const uint32_t drop_fcsfail = 1U << 1;
	const uint32_t drop_probe_req = 1U << 4;
	const uint32_t drop_mcast = 1U << 5;
	const uint32_t drop_bcast = 1U << 6;
	const uint32_t drop_mcast_filtered = 1U << 7;
	const uint32_t drop_a3_mac = 1U << 8;
	const uint32_t drop_a3_bssid = 1U << 9;
	const uint32_t drop_a2_bssid = 1U << 10;
	const uint32_t drop_other_beacon = 1U << 11;
	const uint32_t drop_frame_report = 1U << 12;
	const uint32_t drop_ctl_rsv = 1U << 13;
	const uint32_t drop_cts = 1U << 14;
	const uint32_t drop_rts = 1U << 15;
	const uint32_t drop_duplicate = 1U << 16;
	const uint32_t drop_other_bss = 1U << 17;
	const uint32_t drop_other_uc = 1U << 18;
	const uint32_t drop_other_tim = 1U << 19;
	const uint32_t drop_unwanted_ctl = 1U << 21;
	const uint32_t base_drop_mask = drop_other_bss | drop_other_beacon |
	    drop_frame_report | drop_probe_req | drop_mcast_filtered |
	    drop_mcast | drop_bcast | drop_duplicate | drop_a2_bssid |
	    drop_unwanted_ctl | drop_stbc_multi;
	const uint32_t other_bss_drop_mask =
	    drop_other_tim | drop_a3_mac | drop_a3_bssid;
	const uint32_t ctl1_mask =
	    (1U << 4) | /* DROP_ACK */
	    (1U << 5) | /* DROP_BF_POLL */
	    (1U << 6) | /* DROP_BA */
	    (1U << 7) | /* DROP_CFEND */
	    (1U << 8);  /* DROP_CFACK */
	uint32_t rfcr, rfcr1;
	bool monitor_active;

	mtx_lock(&sc->mtx);
	monitor_active = sc->monitor_active;
	mtx_unlock(&sc->mtx);
	rfcr = mt7902_read(sc, MT7902_REG_WF_RFCR(0));
	rfcr &= ~base_drop_mask;
	if ((flags & MT7902_RX_FILTER_OTHER_BSS) == 0)
		rfcr |= other_bss_drop_mask;
	else
		rfcr &= ~other_bss_drop_mask;

	if (monitor_active)
		rfcr &= ~drop_other_uc;
	else
		rfcr |= drop_other_uc;

	if ((flags & MT7902_RX_FILTER_FCSFAIL) == 0)
		rfcr |= drop_fcsfail;
	else
		rfcr &= ~drop_fcsfail;

	if ((flags & MT7902_RX_FILTER_CONTROL) == 0)
		rfcr |= drop_cts | drop_rts | drop_ctl_rsv;
	else
		rfcr &= ~(drop_cts | drop_rts | drop_ctl_rsv);
	mt7902_write(sc, MT7902_REG_WF_RFCR(0), rfcr);

	rfcr1 = mt7902_read(sc, MT7902_REG_WF_RFCR1(0));
	if ((flags & MT7902_RX_FILTER_CONTROL) == 0)
		rfcr1 |= ctl1_mask;
	else
		rfcr1 &= ~ctl1_mask;
	mt7902_write(sc, MT7902_REG_WF_RFCR1(0), rfcr1);
}

/*
 * Clear stale firmware BSS/beacon-filter state before an unassociated scan.
 * This mirrors mt7921_mcu_set_bss_pm(false): SET_BSS_ABORT is sent before
 * DROP_OTHER_BEACON is cleared so firmware no longer applies BSS-specific
 * beacon filtering to the host scan path.
 */
int
mt7902_mcu_abort_bss(struct mt7902_softc *sc)
{
	uint8_t req[4] = { MT7902_BSS_IDX, 0, 0, 0 };
	bool linked;

	if (sc == NULL)
		return (EINVAL);

	mtx_lock(&sc->mtx);
	linked = sc->station_linked != 0;
	mtx_unlock(&sc->mtx);
	if (linked)
		return (EBUSY);

	return (mt7902_mcu_send_cmd(sc,
	    MT7902_MCU_CE_CMD(MT7902_MCU_CE_SET_BSS_ABORT),
	    req, sizeof(req), false));
}

/* Connac2 UNI sniffer commands used by mt7921_mcu_set_sniffer(). */
int
mt7902_mcu_set_sniffer(struct mt7902_softc *sc, bool enable)
{
	struct {
		uint8_t band_idx;
		uint8_t pad[3];
		uint16_t tag;
		uint16_t len;
		uint8_t enable;
		uint8_t reserved[3];
	} __packed req;

	bzero(&req, sizeof(req));
	req.tag = htole16(0);
	req.len = htole16(8);
	req.enable = enable;
	return (mt7902_mcu_send_cmd(sc,
	    MT7902_MCU_UNI_CMD(MT7902_MCU_UNI_SNIFFER), &req,
	    sizeof(req), true));
}

/* Configure the firmware sniffer to follow the current scan channel. */
int
mt7902_mcu_config_sniffer(struct mt7902_softc *sc,
	struct ieee80211_channel *c)
{
	struct {
		uint8_t band_idx;
		uint8_t pad[3];
		uint16_t tag;
		uint16_t len;
		uint16_t aid;
		uint8_t ch_band;
		uint8_t bw;
		uint8_t control_ch;
		uint8_t sco;
		uint8_t center_ch;
		uint8_t center_ch2;
		uint8_t drop_err;
		uint8_t reserved[3];
	} __packed req;
	uint32_t center_freq;

	if (sc == NULL || c == NULL)
		return (EINVAL);
	center_freq = ieee80211_get_channel_center_freq1(c);
	if (center_freq == 0)
		center_freq = c->ic_freq;
	bzero(&req, sizeof(req));
	req.tag = htole16(1);
	req.len = htole16(sizeof(req) - 4);
	req.ch_band = IEEE80211_IS_CHAN_2GHZ(c) ? 1 : 2;
	req.bw = IEEE80211_IS_CHAN_VHT80(c) ? 1 : 0;
	req.control_ch = c->ic_ieee;
	req.center_ch = ieee80211_mhz2ieee(center_freq,
	    IEEE80211_IS_CHAN_2GHZ(c) ? IEEE80211_CHAN_2GHZ :
	    IEEE80211_CHAN_5GHZ);
	req.sco = req.control_ch < req.center_ch ? 1 :
	    (req.control_ch > req.center_ch ? 3 : 0);
	/* Keep errored frames available to net80211 during passive scanning. */
	req.drop_err = 0;
	return (mt7902_mcu_send_cmd(sc,
	    MT7902_MCU_UNI_CMD(MT7902_MCU_UNI_SNIFFER), &req,
	    sizeof(req), true));
}

/*
 * Configure the Connac2 receive filter before exposing the net80211 VAP.
 * This is the same SET_RX_FILTER command used by mt7921_configure_filter():
 * mode 1 replaces the filter flags, while bit_op/bit_map are reserved for
 * incremental RFCR bitmap changes.
 */
int
mt7902_mcu_set_rxfilter(struct mt7902_softc *sc, uint32_t flags)
{
	struct {
		uint8_t reserved[4];
		uint8_t mode;
		uint8_t reserved2[3];
		uint32_t fif;
		uint32_t bit_map;
		uint8_t bit_op;
		uint8_t pad[51];
	} __packed req;

	uint32_t rfcr;
	int error, bitmap_error, debug;
	bool scanning;

	mtx_lock(&sc->mtx);
	debug = sc->rx_debug;
	scanning = sc->scan_active;
	mtx_unlock(&sc->mtx);
	if (debug > 0 || scanning)
		mt7902_rxfilter_readback(sc, "before");

	bzero(&req, sizeof(req));
	req.mode = flags != 0 ? 1 : 2;
	req.fif = htole32(flags);
	error = mt7902_mcu_send_cmd(sc,
	    MT7902_MCU_CE_CMD(MT7902_MCU_CE_SET_RX_FILTER),
	    &req, sizeof(req), false);
	mtx_lock(&sc->mtx);
	sc->rx_filter_count++;
	sc->rx_filter_flags = flags;
	sc->rx_filter_error = error;
	debug = sc->rx_debug;
	scanning = sc->scan_active;
	mtx_unlock(&sc->mtx);
	if (debug > 0 || scanning)
		device_printf(sc->dev,
		    "RX filter: cmd=%s mode=%u flags=%08x bit_map=%08x error=%d (host TX submission status only; upstream does not request an MCU response)\n",
		    error == 0 ? "submitted" : "failed", req.mode,
		    flags, le32toh(req.bit_map), error);
	DELAY(1000);
	/* Enforce the requested receive policy in RMAC after firmware apply. */
	mt7902_mac_set_rxfilter(sc, flags);
	if (debug > 0 || scanning)
		mt7902_rxfilter_readback(sc, "after-flags");
	if (error != 0)
		return (error);

	/*
	 * Match mt7921_mcu_set_beacon_filter(false): clear RFCR's
	 * DROP_OTHER_BEACON bit when no BSS beacon filter is active.
	 * The base FIF flags do not clear this separate hardware bitmap;
	 * leaving it set suppresses beacons from other BSSs during scans.
	 */
	bzero(&req, sizeof(req));
	req.mode = 2;
	req.bit_map = htole32(MT7902_RFCR_DROP_OTHER_BEACON);
	req.bit_op = MT7902_RX_FILTER_BIT_CLEAR;
	bitmap_error = mt7902_mcu_send_cmd(sc,
	    MT7902_MCU_CE_CMD(MT7902_MCU_CE_SET_RX_FILTER),
	    &req, sizeof(req), false);
	/* Let firmware apply its update before enforcing the RMAC bit. */
	DELAY(1000);
	/*
	 * The asynchronous firmware filter update may leave the RMAC
	 * DROP_OTHER_BEACON bit set on this device.  Keep the MCU update for
	 * firmware state and clear the hardware bit too.
	 */
	rfcr = mt7902_read(sc, MT7902_REG_WF_RFCR(0));
	mt7902_write(sc, MT7902_REG_WF_RFCR(0),
	    rfcr & ~MT7902_RFCR_DROP_OTHER_BEACON);
	rfcr = mt7902_read(sc, MT7902_REG_WF_RFCR(0));
	mtx_lock(&sc->mtx);
	sc->rx_filter_bitmap_count++;
	sc->rx_filter_bitmap = MT7902_RFCR_DROP_OTHER_BEACON;
	sc->rx_filter_bit_op = MT7902_RX_FILTER_BIT_CLEAR;
	sc->rx_filter_bitmap_error = bitmap_error;
	mtx_unlock(&sc->mtx);
	if (debug > 0 || scanning)
		device_printf(sc->dev,
	    "RX filter bitmap: cmd=%s mode=%u bit_op=clear(%u) bit_map=%08x error=%d RFCR=%08x drop_other_beacon=%u\n",
		    bitmap_error == 0 ? "submitted" : "failed", req.mode,
		    req.bit_op, le32toh(req.bit_map), bitmap_error, rfcr,
		    (unsigned int)((rfcr & MT7902_RFCR_DROP_OTHER_BEACON) != 0));
	if ((rfcr & MT7902_RFCR_DROP_OTHER_BEACON) != 0)
		device_printf(sc->dev,
		    "could not clear RFCR DROP_OTHER_BEACON: %08x\n", rfcr);
	if (debug > 0 || scanning)
		mt7902_rxfilter_readback(sc, "after-beacon-bitmap-clear");

	return (bitmap_error);
}

int
mt7902_mcu_read_mac(struct mt7902_softc *sc)
{
	struct mt7902_eeprom_request req;
	struct mt7902_eeprom_response resp;
	size_t resp_len;
	int i, error;
	uint8_t mac_or;

	for (i = 0; i < IEEE80211_ADDR_LEN; i += sizeof(resp.data)) {
		req.addr = htole32(i & ~0x0fU);
		resp_len = sizeof(resp);
		error = mt7902_mcu_send_response(sc,
		    MT7902_MCU_EXT_QUERY(MT7902_MCU_EXT_EFUSE_ACCESS),
		    &req, sizeof(req), &resp, &resp_len);
		if (error != 0)
			return (error);
		if (resp_len < sizeof(resp) || le32toh(resp.valid) == 0)
			return (ENOENT);
		memcpy(sc->macaddr, resp.data + (i & 0x0f),
		    MIN((size_t)sizeof(resp.data) - (i & 0x0f),
		    (size_t)IEEE80211_ADDR_LEN - i));
	}
	mac_or = 0;
	for (i = 0; i < IEEE80211_ADDR_LEN; i++)
		mac_or |= sc->macaddr[i];
	if (mac_or == 0 || ETHER_IS_MULTICAST(sc->macaddr))
		return (EINVAL);
	return (0);
}

int
mt7902_fw_boot(struct mt7902_softc *sc)
{
	uint32_t rx_filter;
	int error, reset_error;

	/* A firmware/WFSYS restart requires MAC_INIT_CTRL and SET_RX_PATH again. */
	mtx_lock(&sc->mtx);
	sc->radio_enabled = false;
	mtx_unlock(&sc->mtx);
	error = mt7902_fw_get(sc, MT7902_FW_PATCH, &sc->fw_patch);
	if (error != 0)
		goto fail;
	error = mt7902_fw_validate_patch(&sc->fw_patch);
	if (error != 0) {
		device_printf(sc->dev, "invalid firmware patch container: %d\n", error);
		goto fail;
	}
	error = mt7902_fw_get(sc, MT7902_FW_WM, &sc->fw_wm);
	if (error != 0)
		goto fail;
	error = mt7902_fw_validate_wm(&sc->fw_wm);
	if (error != 0) {
		device_printf(sc->dev, "invalid WM firmware container: %d\n", error);
		goto fail;
	}
	/* dma_stop may disable bus mastering after a stuck WFDMA engine. */
	error = mt7902_enable_busmaster(sc);
	if (error != 0)
		goto fail;
	error = mt7902_pci_power_on(sc);
	if (error != 0)
		goto fail;
	error = mt7902_dma_init(sc);
	if (error != 0)
		goto fail;
	error = mt7902_irq_setup(sc);
	if (error != 0)
		goto fail;
	error = mt7902_mcu_init(sc);
	if (error != 0)
		goto fail;
	/*
	 * Re-apply the host receive filter on every firmware start, including
	 * hw_start retries after a stop/reset. A monitor VAP additionally needs
	 * control frames and failed-FCS frames for packet capture.
	 */
	rx_filter = MT7902_RX_FILTER_ENABLE | MT7902_RX_FILTER_OTHER_BSS;
	mtx_lock(&sc->mtx);
	if (sc->monitor_active)
		rx_filter |= MT7902_RX_FILTER_CONTROL | MT7902_RX_FILTER_FCSFAIL;
	mtx_unlock(&sc->mtx);
	error = mt7902_mcu_set_rxfilter(sc, rx_filter);
	if (error != 0) {
		device_printf(sc->dev, "could not program MCU RX filter: %d\n",
		    error);
		goto fail;
	}
	error = mt7902_mcu_read_mac(sc);
	if (error != 0) {
		device_printf(sc->dev, "could not read a valid MAC address: %d\n",
		    error);
		goto fail;
	}
	error = mt7902_net80211_attach(sc);
	if (error != 0)
		goto fail;
	mt7902_fw_put(&sc->fw_patch);
	mt7902_fw_put(&sc->fw_wm);
	return (0);

fail:
	device_printf(sc->dev, "firmware boot failed: %d\n", error);
	mt7902_irq_teardown(sc);
	mt7902_dma_stop(sc);
	/* A failed patch or FW_START can leave the ROM/WM MCU holding firmware
	 * ownership.  Linux's forced WPDMA reset also resets WFSYS; do that here
	 * before permitting a later hw_start retry.
	 */
	if (sc->mem != NULL) {
		uint32_t reset;

		reset = mt7902_read(sc, MT7902_REG_WFSYS_RESET);
		mt7902_write(sc, MT7902_REG_WFSYS_RESET,
		    reset & ~MT7902_WFSYS_RESET_B);
		DELAY(50000);
		reset = mt7902_read(sc, MT7902_REG_WFSYS_RESET) |
		    MT7902_WFSYS_RESET_B;
		mt7902_write(sc, MT7902_REG_WFSYS_RESET, reset);
		reset_error = mt7902_wait(sc, MT7902_REG_WFSYS_RESET,
		    MT7902_WFSYS_INIT_DONE, MT7902_WFSYS_INIT_DONE, 500000);
		device_printf(sc->dev,
		    "failed-boot WFSYS recovery %s control=%08x LPCTL=%08x misc=%08x\n",
		    reset_error == 0 ? "complete" : "timed out",
		    mt7902_read(sc, MT7902_REG_WFSYS_RESET),
		    mt7902_read(sc, MT7902_REG_CONN_ON_LPCTL),
		    mt7902_read(sc, MT7902_REG_CONN_ON_MISC));
	}
	mt7902_fw_put(&sc->fw_patch);
	mt7902_fw_put(&sc->fw_wm);
	return (error);
}
