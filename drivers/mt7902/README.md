# Native FreeBSD MT7902 driver

This directory contains a native FreeBSD PCI/MMIO/busdma implementation for
MediaTek MT7902 (`14c3:7902`). It has no LinuxKPI or mac80211 runtime
dependency. The sibling `rtw88_native` driver is the FreeBSD lifecycle and
net80211 reference; Linux `mt76` is used as the hardware protocol reference.

## Implemented

* PCI ID probe, BAR0 mapping, PCI bus mastering, chip ID validation, and
  bounded direct, fixed-window, and remapped register access.
* Connac2 firmware container parsing and validation for the WM image and ROM
  patch image, with FreeBSD `firmware_get()`/`firmware_put()` ownership.
* Native busdma-backed WFDMA TX, firmware-download, MCU event, and ordinary RX
  rings. The MT7902-specific layout uses RX event ring 0, data RX ring 2,
  one 2048-entry band-0 data TX ring on queue 0, MCU-WM TX ring 15, and
  firmware-download TX ring 16. The four WME access categories share the data
  ring and are selected in the Connac2 TXD.
* MSI/legacy interrupt setup, MCU event processing, serialized
  response-bearing MCU transactions (the firmware exposes one response
  mailbox), sequence-matched response wakeups, PCIe MCU RX-wake handling, and native firmware download commands.
  RX ring 0 is shared by MCU events and TX-status notifications; the receive
  worker dispatches by RXD packet type, so short 16-byte TXS headers are not
  mistaken for truncated MCU responses. Data ring 2 is polled after either
  ring-0 or ring-2 receive interrupts to handle coalesced notifications.
* Firmware startup and WFSYS recovery, with process-context `hw_start`
  retry/stop controls. WFDMA shutdown waits for TX/RX idle; if the engines do
  not quiesce, PCI bus mastering is disabled before ring memory is released.
* Native net80211 STA/monitor registration, 2.4/5 GHz legacy plus firmware-
  gated 802.11n/ac channel modes, software scanning, acknowledged channel
  changes, and station/BSS association. HT/VHT interface capabilities, NSS,
  MCS maps and channel widths are derived from firmware capability data.
  Association sends Connac2 BSS basic/QBSS and SET_BSS_ABORT /
  SET_BSS_CONNECTED commands, plus per-peer STA_REC BASIC/HT/VHT/PHY/RA/STATE
  and WTBL GENERIC/RX/HT/VHT/HDR_TRANS records. Legacy and HT MCS masks and
  VHT RX/TX maps are taken from the negotiated FreeBSD node. Firmware-backed
  TX-originator and RX-recipient Block Ack sessions update WTBL_BA and
  STA_REC_BA while FreeBSD retains the native BA state/reorder machinery.
  BA commands are submitted asynchronously from net80211 callbacks to avoid
  blocking the single RX/MCU-event worker. Disconnect removes the station and
  resets its WTBL entry. HE and 6 GHz are intentionally disabled.
* Negotiated legacy CCK/OFDM rate masks and AP basic rates are passed to the
  firmware. Fixed-rate management/multicast TX chooses the lowest AP basic
  rate when associated, with 1 Mbps CCK / 6 Mbps OFDM defaults for
  unassociated operation.
* A Connac2 RXD decoder with bounds-checked optional groups, channel/RCPI,
  TSF and P-RXV legacy/HT/VHT rate metadata. Native 802.11 frames go directly
  to `ieee80211_input_mimo_all()`. For associated unicast data with RXD group 4,
  translated Ethernet headers are reconstructed into native 802.11 headers
  using the peer/BSSID, frame-control, sequence, QoS and HT-control fields;
  EtherType payloads regain RFC1042/bridge-tunnel LLC/SNAP. Translated
  protected frames and translated A-MSDU payloads are rejected because they
  require further crypto/aggregation validation. Hardware decryption/IV/MIC
  stripping is not claimed.
* RX descriptor rearming that rotates completed buffers into the reserved
  producer slot, preserving descriptor-to-buffer ownership across ring wrap.
  Scan-end RX/drop counters and last-RXD diagnostics are available. A monitor
  VAP requests control and failed-FCS frames, receives FCS/TKIP-MIC error flags,
  and gets ICV-failed frames through radiotap only; ICV errors never enter the
  normal station input path.
* Native FreeBSD radiotap attachment for monitor/BPF use. RX reports
  channel frequency/flags, dBm signal/noise and failed-FCS state; ICV-failed
  frames are tapped only to monitor listeners. TX reports channel metadata.
  TSFT and PHY rate fields are deliberately omitted until the RX descriptor's
  TSF/rate information is decoded.
* One 2048-entry Connac2 band-0 data TX ring on WFDMA queue 0, shared by
  four FIFO software queues, one per FreeBSD WME access category. Each
  descriptor carries the Connac2 radio queue in TXD0.QIDX, and
  the native WME callback programs per-AC EDCA contention parameters through
  CE `SET_EDCA_PARMS`. The 8192-entry firmware token table is independent of
  descriptor indices. Software records the slot for each active token. A slot
  becomes reusable after descriptor completion and firmware TX_FREE. The 32-byte hardware TXP carries up to
  four segments mapped directly from the mbuf chain, each with a 12-bit length
  and a last-segment bit; only the 64-byte TXWI/TXP pair is stored in the permanent
  per-descriptor DMA buffer. Descriptor-done advances the queue. TX_FREE releases
  the payload mapping and completes the mbuf. Chains exceeding four DMA segments
  are defragmented once before mapping; total payload length can span all four
  segment slots.
  TX submissions are asynchronous: the driver reclaims a slot only after its
  DMA-done bit is visible, and TX-done/TX_FREE events resume a queue that hits
  backpressure. This avoids serially waiting for every descriptor before
  submitting the next packet. TX producer-index doorbells are coalesced once
  in bounded groups of up to eight submitted packets, and are flushed
  immediately on ring backpressure. Each RX poll pass batches its ring
  producer-index update after recycling completed buffers. RX buffers use
  receive-direction DMA synchronization only. TX has a separate taskqueue thread, while IRQ,
  RX, and MCU event processing remain on their worker. Linux mt76 batches RX
  buffer refill in `dma.c` and uses a TX NAPI poller to reclaim completed
  descriptors independently of RX (`mt792x_dma.c`); the FreeBSD implementation
  follows the same queue-refill approach.
  TXS final-rate and retry/ACK feedback is fed into FreeBSD net80211 rate
  control for the associated peer; firmware RA still selects per-packet rates.
* Native FreeBSD PCI `device_suspend`/`device_resume` methods. The driver
  suspends net80211 VAPs, stops WFDMA, reloads firmware on resume, and then
  restores the VAP state with `ieee80211_resume_all()`.
* An optional, separate `ng_ubt_mt7902` USB subclass. It validates the
  MT7902 79xx Bluetooth firmware section map, sends WMT patch-download
  commands over the USB control pipe, and inherits HCI/ACL/SCO and Netgraph
  operation from FreeBSD `ng_ubt`.

## Build

Build the Wi-Fi module on FreeBSD with:

```sh
make -C sys/dev/mt76/mt7902 SRCTOP=/usr/src
```

The standalone module entry point is also supported:

```sh
make -C sys/modules/mt7902_native SRCTOP=/usr/src
```

The repository's FreeBSD CI job builds both Wi-Fi entry points and the optional
Bluetooth module against FreeBSD 15.1.
The Bluetooth module is built separately:

```sh
make -C sys/dev/mt76/mt7902 -f Makefile.bt SRCTOP=/usr/src
```

Install `mediatek/BT_RAM_CODE_MT7902_1_1_hdr.bin` where FreeBSD's firmware
loader can resolve the `firmware_get()` name before attaching the Bluetooth
USB interface. The Bluetooth subclass recognizes `0e8d:7902` and common
`13d3` OEM IDs. Its probe performs the WMT firmware load before `ng_ubt`
attaches, so a missing firmware file or failed transfer prevents that USB
driver from attaching.

Wi-Fi firmware startup runs automatically when the PCI device attaches.
net80211 assigns the next free WLAN name (for example, `wlan1` when another
wireless interface already owns `wlan0`). If startup fails, use:

```sh
sysctl dev.mt7902_native.0.hw_start=1
```

Setting `hw_start=0` stops the IRQ and DMA engines. The sysctl is intended
for recovery/diagnostics; normal operation starts the firmware during attach.

## Remaining limitations and validation

Firmware boot and net80211 registration have been observed on MT7902 hardware.
That confirms PCI/MMIO, firmware transfer, MCU response handling, and the
firmware-ready handshake. The recent code also builds in FreeBSD 15.1 CI.
Neither result proves that scanning, association, traffic, suspend/resume, or
Bluetooth operation works reliably over the air/on the device.

The RX implementation is not yet a complete replacement for all mt76 RX
features. It accepts native 802.11 frames and reconstructs associated unicast
translated Ethernet data when RXD group 4 is present. Translated protected
frames and translated A-MSDU frames remain rejected until their crypto and
aggregation metadata are implemented. Native hardware-deaggregated A-MSDU
subframes are passed through FreeBSD's A-MSDU receive path; HT Block Ack
sessions use FreeBSD's software reorder state with matching Connac2 WTBL/STA
records. ICV-failed frames are radiotap-only. All protected traffic and BA
sessions still need over-the-air validation.

TX uses one band-0 data DMA ring and four radio access categories with
FreeBSD WME/EDCA programming. The driver keeps each packet/node pending until
the firmware's Connac2 TX_FREE notification returns its MSDU token, then
completes the net80211 packet with the reported success/failure status.
Outstanding packets are failed and drained only after WFDMA is stopped.
TXS notification records are parsed for per-record WCID/PID/rate, ACK/RTS/queue
timeouts, failure/retry counts, and transmitted MPDU bytes. Associated peer
final-rate and retry/ACK feedback is passed to FreeBSD's rate-control interface;
firmware RA selects packet rates. This is not yet full mt76 firmware rate-control
parity. BA sessions are programmed in Connac2 and FreeBSD handles its native
aggregation/reorder state, but aggregate TX/RX completion and sustained AMPDU
traffic require hardware validation. Hardware key offload, power-save buffering,
and stronger queue backpressure remain unimplemented.

Scanning currently uses FreeBSD's software scanner and normal channel-switch
and probe-request TX paths. The channel-switch command waits for firmware
acknowledgement; ring-0 TXS notifications are recognized, and ring 2 is polled
on shared ring-0 interrupts as well as its own data interrupt. Hardware
beacon reception and scan results still require confirmation on the device.
Dedicated firmware hardware scan, scheduled scan, scan cancellation offload,
and complete regulatory-domain handling remain outstanding. Firmware-gated
HT/VHT mode/channel capabilities and peer MCS negotiation are now connected
to net80211, but end-to-end 802.11n/ac traffic still requires hardware testing.
HE and 6 GHz remain deliberately disabled.

The PCI suspend/resume hooks are implemented but have not been tested on
physical MT7902 hardware. Runtime power management, WoWLAN, thermal/SAR
control, advanced statistics, autonomous firmware recovery, and complete
device reset sequencing still need work.

The Bluetooth WMT patch transfer is implemented, but firmware activation,
subsequent generic HCI setup, suspend/resume, and the Netgraph data path have
not been validated on MT7902 hardware.

A successful module build is necessary but not sufficient. Validate scan
results, authentication/association, DHCP and sustained traffic, protected
traffic, monitor capture, recovery after suspend/resume, disconnect/reconnect,
module unload, and Bluetooth separately on hardware. Preserve the working
RTW88 interface while testing MT7902 as a separate VAP.

## Continuous integration

The FreeBSD 15.1 workflow builds all four native modules, loads the queue
regression module and exercises MT7902 reclaim in a VM. Scanning, association,
suspend/resume and sustained wireless throughput still require physical hardware.

## Explicit Linux parity differences still open

The following are known port deltas, not claims of upstream equivalence:

| Area | Linux MT7902 reference at `87b67aa8` | Current FreeBSD implementation |
|---|---|---|
| Data TX ring | One 2048-descriptor band-0 data ring; logical AC queues share it | Four host AC queues feed one 2048-descriptor band-0 ring. TXD0.QIDX selects BK=0, BE=1, VI=2 or VO=3. |
| TX token table | 8192 tokens | 8192 pending tokens, allocated independently of DMA ring slots |
| RX buffer size | 2048 bytes | 4096 bytes |
| RX data ring | 1536 descriptors | 1536 descriptors |
| RX event ring | MT7902-specific 512 descriptors | 512 descriptors |
| MCU-WM queue | Hardware queue 15; no MCU-WA RX ring | Queue 15; no MCU-WA RX ring |
| Firmware-download queue | Hardware queue 16 | Queue 16 |

Linux aliases the logical AC queues to queue 0 in
`mt76_connac_init_tx_queues()`. When writing an ordinary data descriptor it
also maps the mac80211 AC into TXD0.QIDX. FreeBSD uses the same radio indexes,
with a named translation from net80211's different AC numbering. Both the
descriptor and the firmware EDCA request now use that translation.
The host scheduler serves backlogged voice, video, best-effort and background
queues in a 4:3:2:1 packet ratio. MT7902 allocates 64 bytes of metadata per
data TX slot and maps the payload separately. RX buffers remain 4096 bytes.

Other outstanding feature differences include translated multicast/broadcast
RX, translated protected RX, translated A-MSDU, full mt76 per-station rate
control, complete hardware key management, power-save buffering, SAR/regulatory
integration, autonomous firmware recovery and runtime power management. The
Wi-Fi 5 HT/VHT/BA integration is code-connected but is not a claim of complete
802.11n/ac interoperability until it passes physical-device testing.

## Hardware diagnostic capture

The committed diagnostic capture from 2026-12-02 did **not** contain a
completed MT7902 connection attempt: the captured `wlan1` interface was
administratively down in both snapshots, the scan and station files were
empty, no WPA log was present, and no MT7902 scan/RX events followed VAP
registration. Those logs confirm PCI attach, firmware startup and VAP
registration only; they do not establish an authentication, association,
WPA or RX-path failure.

Use the experimental collector from the repository root:

```sh
sudo sh tools/mt7902-diagnose.sh wlan1 /etc/wpa_supplicant.conf 180
```

It requires root, verifies that the selected VAP is parented by
`mt7902_nativeN`, checks `hw_start=1`, raises the VAP and verifies the
administrative `UP` flag before starting WPA. It captures foreground
`wpa_supplicant -dd` output, net80211 debug, dmesg, scan results, station
state, driver sysctls and packet counters. It does not copy the WPA config.
The archive is created under `/var/tmp`; inspect its WPA log for private
network identifiers before sharing it.

The collector improves evidence quality but is not a driver fix and has not
yet completed an over-the-air validation run. Do not infer a radio-path defect
from an empty scan/status snapshot unless the VAP was demonstrably UP and the
collector produced a WPA log.
