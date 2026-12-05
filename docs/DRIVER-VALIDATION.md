# Station recovery and wired PS3 input

## MT7902

The PCIe data ring contains 2,048 descriptors and reserves one empty slot.
The previous reclaim routine returned immediately when the descriptor DMA map
handle was NULL. FreeBSD's x86 bounce implementation deliberately returns a
NULL map for coherent allocations that need no bouncing. On that backend,
hardware could complete every submission while the software queue count
continued to grow. At 2,047 outstanding software entries, new data and
management frames encountered permanent backpressure. Elapsed time depends
on packet rate. An IOMMU backend returning a non-NULL handle does not take this
particular path.

Reclaim now checks the descriptor allocation and returns completed slots.
The payload mapping and its mbuf stay pinned until firmware returns that
packet's TX_FREE token. A delayed firmware completion can temporarily block
reuse of the corresponding ring slot. On shutdown the driver stops DMA before
unmapping outstanding buffers. This follows the distinction between DMA queue
cleanup and token completion in morrownr/mt76, revision
`e65f292d2e8ce442efd8f63eb4aae1a5577faa2f`, in `mt7921/mac.c` and
`mt76_connac_mac.c`. Temporary net80211 sleep and channel-switch states keep
the association. A real leave uses the cached peer and clears local state even
when a firmware teardown command fails.

### MT7902 association parameters

On an associated station, `sysctl dev.mt7902_native.0.vht_opmode` reports the
last VHT operating-mode byte acknowledged by firmware. Values 0, 1 and 2
mean 20, 40 and 80 MHz for one spatial stream. For two streams the values
are 16, 17 and 18. A value of -1 indicates no VHT association. These values
describe the peer record. Individual frame rates can vary.

In a FreeBSD 15.1 VM with a simulated two-stream VHT80 peer, the original
association path submitted 16 and the updated path submitted 18. With distinct
test AIFS values of 3 for best effort and 7 for background, the old firmware
command placed them in slots 1 and 0 respectively. The updated command placed
them in slots 0 and 1. HT and VHT aggregate-length exponents changed from 0
(8,191 bytes) to 3 (65,535 bytes). The VM captured commands at the firmware
interface. Use the wired-peer throughput test below for over-the-air results.

## Native RTL8822BU

The native RTL8822BU has USB transfers and a different failure path. The old
channel callback could silently discard the scanner's return to the associated
channel during other hardware I/O. Scan filter and scan gain restoration could
also be lost. The callbacks now wait for ordinary hardware work to finish and
exit during shutdown. The RTW88 station keeps its peer across sleep and channel
switches. Its TX task yields after a bounded batch so synchronous USB writes
cannot monopolize the shared worker while receive traffic is queued.

Linux RTW88 maps all four ordinary traffic categories to TID-based queues.
The old FreeBSD code sent unicast voice and video to the beacon queue due to
different Linux and FreeBSD category numbering. The new code reads the TID
from the actual frame. Protected frames have a contiguous writable header
and room for the cipher IV before software encryption. These changes apply
to the native module for `0bda:b812`. USB completion still does not establish
over-the-air acknowledgement. The native radio still advertises 20-MHz legacy
rates. HT/VHT aggregation and broader chipset support remain open work.

## Measuring queue service and throughput

Both native drivers expose the number of frames removed from each host queue
as `tx_dequeued_bk`, `tx_dequeued_be`, `tx_dequeued_vi` and `tx_dequeued_vo`.
The counts track software service. Over-the-air retransmissions, acknowledgements
and channel airtime require separate measurements. With all four queues backlogged
the host schedules four voice, three video, two best-effort and one background
frame per ten selections. Unused service slots pass immediately to active queues.

Use the same WME-enabled AP, band, channel width and wired LAN peer for each
build. Test each adapter separately. On the peer start `iperf3 -s`. With
`peer` set to its IP address, run these from FreeBSD:

```sh
sysctl -a | grep 'tx_dequeued_'
iperf3 -c "$peer" -t 60
iperf3 -c "$peer" -R -t 60
iperf3 -c "$peer" -S 0x20 -t 90 &
bulk=$!
ping -c 60 "$peer"
wait "$bulk"
sysctl -a | grep 'tx_dequeued_'
```

Record uplink and downlink throughput, loaded ping latency and loss. Repeat
three times before and after the change. The marked uplink uses IP precedence
1 (background) on a QoS association. AP admission policy can downgrade a class.
Use the counters to check which classes actually changed. Native RTL8822BU now
negotiates WME and applies the AP's contention parameters and slot time. Its
supported data modes remain legacy 20 MHz. Enabling HT/VHT rates additionally
requires peer capabilities, firmware rate masks and aggregation support.

## Build and switch an existing installation

Build on the target with the source tree for its kernel. The source bundle
contains the code and module Makefiles. From its top-level directory run:

```sh
freebsd-version -kru
SRCROOT=/usr/src sh tools/build-native-module.sh
ls -lh build-native/*.ko
```

For a PC already using the repository's startup services and firmware, keep
a local console and save the installed drivers before replacing them. Run
these commands from the same directory. The backup path is printed for use
at the console. Reboot when ready to switch the already-loaded modules.

```sh
set -eu
backup=$(sudo mktemp -d /boot/modules/driver-backup.XXXXXXXX)
echo "$backup"
for module in if_mt7902_native if_rtw88_native ps3joy; do
    if [ -f "/boot/modules/$module.ko" ]; then
        sudo cp -p "/boot/modules/$module.ko" "$backup/"
    fi
    sudo install -m 0555 "build-native/$module.ko" "/boot/modules/$module.ko"
done
sudo kldxref /boot/modules
```

Restore a previously installed module by copying its saved file back to
`/boot/modules/`, running `kldxref /boot/modules` as root and rebooting.
For a first installation see the separate Wi-Fi autostart guides for firmware,
wpa_supplicant and VAP configuration. The optional Bluetooth module is
independent of these Wi-Fi fixes. A desktop logout leaves the kernel driver
loaded.

## MT7902 poweroff and reboot

Install the rebuilt `if_mt7902_native.ko` in the directory used for your current
module. The repository installer uses `/boot/modules`. Keep a backup. Replacing
the file affects the next boot. The transition out of the current session still
uses the driver already loaded in memory.

After booting the updated driver, test one normal reboot with Wi-Fi associated.
Confirm that the machine reaches firmware startup or the FreeBSD loader again.
Then test a normal poweroff and confirm that the system power indicator goes
out. A dark display and the console message `All buffers synced` establish
different milestones from completed poweroff. A verbose boot enables an MT7902
shutdown message with the final PCI command register. Bit 2 clear means PCI
bus mastering is disabled. A serial console can capture this message if the
display has already switched off.

The FreeBSD 15.1 VM regression used a QEMU shared-memory PCI function in place
of the MT7902. The test build changed only the probe IDs and BAR number.
With seeded register values the old driver left both interrupt gates and
the TX/RX DMA enable bits set after poweroff. The patched callback cleared
them on poweroff and reboot, including when the simulated busy bits stayed
set. The test also invoked the callback twice on the same attachment and
verified that PCI command bit 2 cleared. This exercises the kernel handoff.
Radio firmware behavior and the laptop's ACPI power transition require
physical hardware.

## Verify the reported disconnect

Use each adapter independently. Confirm the test peer is on the LAN and
that traffic goes through the VAP under test. Choose an IP that answers
ICMP. Use a second console during the test.

```sh
printf 'IPv4 address of the LAN test host: '
read -r peer
ifconfig wlan1           # use wlan0 for the default RTW88 setup
route -n get "$peer"
ping -c 4096 -i 0.2 "$peer"
```

An unprivileged ping may require a one-second interval. On the MT7902, sample
`sysctl dev.mt7902_native.0.tx_submitted dev.mt7902_native.0.tx_reclaimed dev.mt7902_native.0.tx_pending`
before and during traffic. Identify the actual device prefix with
`sysctl -aN | grep '\.tx_reclaimed$'`. The first two counters reset at scan
start. During one association both should pass 2,047 and keep advancing.
Pending packets should drain when traffic stops. On RTW88 inspect
`sysctl dev.rtw88_native.0` for USB TX completions/errors, received beacons
and the AP's most recent disassociation reason. Run once under load, then
leave each adapter idle for at least ten minutes. Finally turn the test AP
off and back on. Check that the VAP reassociates and that traffic resumes
without restarting the driver. If it fails, save the counter values on both
sides of the failure, the VAP status and timestamped AP/driver logs.

## Wired Sony controller

Load `ps3joy.ko` as root with the controller unplugged, then plug it in.
Check dmesg for "ps3joy USB controller attached". It uses the uhid device
class so the raw node shares unit numbering with other USB HID devices.
The kernel publishes evdev input as well as a raw 49-byte HID report.
A user in the operator group can read the driver's evdev node. The
wired target is USB `054c:0268`. Bluetooth controllers, effect uploads,
LED output and clone-specific handshakes are outside the verified input path.

With `evtest`, select the Sony device and check Cross/South, Circle/East,
Square/West, Triangle/North, Guide, all D-pad directions, both sticks and
analog L2/R2. Start a raw-HID reader or SDL application on the controller
and close it while evtest runs. Sticks and buttons should keep producing
events. Repeat after unplug/replug.

SDL2's BSD joystick backend enumerates `/dev/uhidN`. If an application
uses that backend and needs a standardized GameController mapping, build
the helper with SDL2 2.24 or newer. It reads the actual GUID, supplies
bindings for this driver's HID layout to the child process, and leaves
other GUIDs available. Run as the same user who runs the game.

```sh
cc $(sdl2-config --cflags) tools/ps3joy-sdl2.c $(sdl2-config --libs) -o ps3joy-sdl2
./ps3joy-sdl2                         # prints the mapping
./ps3joy-sdl2 /path/to/your/sdl2-game
```

Applications using SDL HIDAPI or evdev have their own mappings. Test the
backend your game actually selects. An SDL application must enable joystick
or gamepad input to consume events.

## Kernel regression without a radio

In a disposable FreeBSD amd64 VM, build the test copy of the MT7902 driver
with the exports below so the test can invoke the reclaim and receive workers. Compile both against the same source revision and
kernel headers. From a fresh checkout, as a normal user:

```sh
make -C drivers/mt7902 EXPORT_SYMS='mt7902_tx_reclaim mt7902_rx_task mt7902_event_task'
make -C tests/mt7902_reclaim
```

With the regular driver unloaded in the test VM, use the generated modules:

```sh
sudo kldload "$(make -C drivers/mt7902 -V .OBJDIR)/if_mt7902_native.ko"
sudo kldload "$(make -C tests/mt7902_reclaim -V .OBJDIR)/mt7902_reclaim_test.ko"
dmesg | grep -E 'mt7902 (reclaim test|.*ring TX_FREE test)' | tail -3
sudo kldunload mt7902_reclaim_test
sudo kldunload if_mt7902_native
```

The test allocates a real coherent descriptor ring through busdma. It marks
three batches of 2,047 descriptors complete and checks queue progress across
two ring wraps. It also injects a TX_FREE for a mapped payload into each RX
ring and checks that the worker releases the payload and its token. A second
descriptor verifies that both workers also consume TX status records. On hardware,
`dev.mt7902_native.0.rx_data_tx_free` counts notifications arriving on the
data ring since attach. A zero value is expected if firmware sends them all on
the event ring.


## Recorded results

On a FreeBSD 15.1-RELEASE amd64 VM, the original revision
`48d66b51ed3a` reported `NULL map=1, reclaimed=0, queued=2047, error=5`.
The same regression running against this patch reported
`NULL map=1, reclaimed=6141, queued=0, error=0`. The two drivers ran
against the same kernel and each test used its matching driver headers.

The four kernel modules built with the native FreeBSD toolchain and passed
load/unload checks in the VM. The four portable MT7902 parser/encoder tests
passed. FreeBSD libusbhid decoded the 49-byte input report, all six axes and
17 button press/release pairs. A separate SDL2 2.32.4 virtual-controller test
on Linux used the mapping emitted by the launcher and verified all 15 standard
buttons and both endpoints of all six axes. These tests did not exercise a physical radio,
a real game controller, or a particular game's SDL configuration.

## Reference code

- [FreeBSD 15.1 x86 coherent DMA allocation](https://github.com/freebsd/freebsd-src/blob/releng/15.1/sys/x86/x86/busdma_bounce.c)
- [FreeBSD net80211 station state transitions](https://github.com/freebsd/freebsd-src/blob/releng/15.1/sys/net80211/ieee80211_sta.c)
- [MediaTek TX completion](https://github.com/morrownr/mt76/blob/e65f292d2e8ce442efd8f63eb4aae1a5577faa2f/mt7921/mac.c) and [Connac payload unmapping](https://github.com/morrownr/mt76/blob/e65f292d2e8ce442efd8f63eb4aae1a5577faa2f/mt76_connac_mac.c)
- [RTW88 USB queue selection in the repository's LinuxKPI reference](../drivers/rtw88/linuxkpi/usb.c)
- [Sony wired Sixaxis activation](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-sony.c) and [SDL2 BSD HID input](https://github.com/libsdl-org/SDL/blob/SDL2/src/joystick/bsd/SDL_bsdjoystick.c)
