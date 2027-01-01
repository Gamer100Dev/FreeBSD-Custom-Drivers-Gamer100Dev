# MT7902 roaming, Bluetooth USB attach and DualShock 3

## Build and activate

Use the FreeBSD source tree matching the running kernel and base system. From the repository root:

```sh
set -e
SRCROOT=/usr/src sh tools/build-native-module.sh
SRCROOT=/usr/src sh tools/build-roaming-supplicant.sh
cc -Wall -Wextra -Werror tools/ps3joy-rumble.c -o build-native/ps3joy-rumble
```

For an existing installation, save the current modules and configuration. Run this from a local console. It stages the replacements for the next boot.

```sh
set -e
backup=$(sudo mktemp -d /boot/modules/radio-backup.XXXXXXXX)
echo "Backup directory: $backup"
sudo cp -p /etc/rc.conf "$backup/rc.conf"
if [ -f /boot/loader.conf ]; then sudo cp -p /boot/loader.conf "$backup/loader.conf"; fi
for m in if_mt7902_native ng_ubt ng_ubt_mt7902 ps3joy; do
    if [ -f "/boot/modules/$m.ko" ]; then sudo cp -p "/boot/modules/$m.ko" "$backup/"; fi
    sudo install -m 0555 "build-native/$m.ko" "/boot/modules/$m.ko"
done
sudo kldxref /boot/modules
sudo install -d /usr/local/libexec
sudo install -m 0555 build-native/wpa_supplicant /usr/local/libexec/wpa_supplicant-roaming
sudo sysrc wpa_supplicant_program=/usr/local/libexec/wpa_supplicant-roaming
sudo sysrc -f /boot/loader.conf ng_ubt_name=/boot/modules/ng_ubt.ko ng_ubt_load=YES
sudo sysrc -f /boot/loader.conf ps3joy_load=YES
```

Keep your existing Wi-Fi startup and MediaTek Bluetooth firmware setup. The loader override selects the patched generic transport even when the stock copy is in `/boot/kernel`. Reboot when ready. `ps axww | grep '[w]pa_supplicant'` shows the running binary. To roll back, restore the previous `wpa_supplicant_program`, `ng_ubt_name`, `ng_ubt_load` and `ps3joy_load` values (remove any newly added keys), restore any backed-up module used by the old configuration, run `sudo kldxref /boot/modules`, and reboot.

## Roaming between two BSSIDs

The MT7902 now uses the strongest valid received-power measurement among its configured chains. RCPI values above 220 are unavailable or reserved. Previously a first-chain value of 255 became 0 dBm even when another antenna had a genuine reading. The driver also clips signals below its noise floor before reporting the relative strength to net80211.

The patched base supplicant marks FreeBSD scan levels as dBm when the driver supplies a plausible negative noise floor and signal. This enables its SNR and estimated-throughput calculations. During a normal scan-driven reassociation, it holds a current AP at −70 dBm or better when the candidate offers less than 6 dB improvement, the two APs have the same band and reported channel width, and the candidate's estimated throughput is at most 25% higher. Otherwise the ordinary supplicant decision applies. Explicit preferred-BSSID selection, a missing current AP and reconnect after a link loss retain their existing paths. The two thresholds are policy choices for a healthy link. Both network names and credentials can stay as configured.

Check `wpa_cli -i wlan1 status` for the associated BSSID and `wpa_cli -i wlan1 scan_results` for the latest cached candidate levels. With one terminal pinging the LAN gateway once per second, walk from one AP to the other, pause near the crossover, then walk back. Record BSSID changes, missed gateway pings and elapsed time. The MT7902 station maintains one association at a time. Roaming between independent APs involves a handoff, and the gateway test also depends on both APs providing the same LAN/subnet.

In a replay of the roaming decision, a candidate 4 dB stronger on an equally wide channel stayed below the handoff margin. A 6 dB improvement, a current signal below −70 dBm, a band or width change, and an estimated gain above 25% each handed the decision back to the existing policy. These checks cover the decision rules. Actual handoff duration depends on the APs and the authentication exchange.

## Bluetooth USB attach

The reported IMC Networks device presents class e0/01/01 on all three interfaces. Interface 0 has interrupt IN (0x81), bulk IN (0x82) and bulk OUT (0x02). Interface 1 supplies optional SCO audio alternates. Interface 2 has interrupt endpoints 0x8a and 0x0a. The generic `ng_ubt` probe now checks the three HCI/ACL endpoints before accepting an interface. The old class-only match could send interface 2 through attach and ask for a nonexistent fourth interface, producing `ubt1 attach returned 6`. In a host-side replay of the generic probe against the endpoint types in the USB dump, the old probe accepted all three interface layouts. The patched probe accepted only interface 0 as a controller. Interface 0 can still claim its normal SCO companion.

After reboot, use the device numbers from `usbconfig list`:

```sh
usbconfig -d ugen0.4 show_ifdrv
hccontrol read_node_list
hccontrol -n ubt0hci read_bd_addr
```

A returned local Bluetooth address confirms that the primary HCI node can exchange commands. If no node responds, capture `usbconfig -d ugen0.4 dump_device_desc` and the `ubt`/firmware messages in `dmesg`. The auxiliary-interface fix and successful firmware initialization are independently observable.

## Wired rumble

Connect the Sony 054c:0268 after loading `ps3joy`. Find its uhid unit with `usbconfig -d ugen0.2 show_ifdrv`. A process with write access to that node can submit the 49-byte effects report with `USB_SET_REPORT` or `write(2)`. The operator group has write access under the driver's default device permissions. Close applications holding the output node before running the pulse test:

```sh
./build-native/ps3joy-rumble /dev/uhid0
```

For games that use SDL2's BSD joystick backend, build SDL2 with the included port patch. On a clean `devel/sdl20` work directory for SDL 2.32.10:

```sh
set -e
port=/usr/ports/devel/sdl20
sudo make -C "$port" patch
srcdir=$(make -C "$port" -V WRKSRC)
sudo patch -d "$srcdir" -p1 < patches/sdl2/0001-freebsd-dualshock3-rumble.patch
sudo patch -d "$srcdir" -p1 < patches/sdl2/0002-freebsd-uhid-hotplug.patch
sudo make -C "$port" reinstall
```

Restart the game so it loads that SDL2 library. Games bundling their own SDL need the change in their own build. The driver continues to publish evdev input. This rumble implementation targets wired HID and SDL2's BSD backend.

## Pair the pad to the PC over USB

Use the Bluetooth host address from the HCI node. Either router's Wi-Fi BSSID identifies a different device. Install the FreeBSD Sixaxis Bluetooth service, then select the pad and HCI node explicitly. The helper checks the Sony USB ID, skips the write when already paired, and verifies the stored address afterward.

```sh
set -e
sudo pkg install -y btsixad
sudo sysrc btsixad_enable=YES
sudo service devd restart
sudo service btsixad status >/dev/null 2>&1 || sudo service btsixad start
sudo sh tools/ps3joy-pair.sh ugen0.2 ubt0hci
```

Unplug USB, press **PS**, then check for `/dev/btsixa*`. Pairing changes which host the pad reconnects to. With multiple Bluetooth adapters, set `btsixad_bdaddr` to the chosen host address and restart the service. To automatically pair genuine Sony pads whenever plugged in, the package supports the opt-in setting `sudo sysrc btsixad_pair=YES`; set `btsixad_bdaddr` first on a multi-adapter machine. Wireless input is provided by btsixad through its virtual HID device. The wired rumble test addresses the USB driver.

[FreeBSD btsixad manual](https://man.freebsd.org/cgi/man.cgi?query=btsixad&sektion=8)

## DualShock 3 over Bluetooth with Firefox and Wine

The patches target FreeBSD 15, btsixad 0.1.1 and SDL 2.32.10. Install the stock
btsixad package first for its rc.d script and devd rules. The build helper
verifies the FreeBSD port's SHA-256 before extraction. It also accepts a local
source archive as its first argument. Run from the repository root.

```sh
sh tools/build-btsixad.sh
sudo service btsixad stop
sudo cp -p /usr/local/sbin/btsixad /usr/local/sbin/btsixad.stock
sudo install -m 555 -o root -g wheel ./btsixad-ds3 /usr/local/sbin/btsixad
sudo sysrc btsixad_uhid_min=8
```

Set the following in `/etc/rc.conf.d/btsixad`. Replace the placeholders with
your desktop login and **the controller's own Bluetooth address**. Find the
remote address with `hccontrol -n ubt0hci read_connection_list` while connecting.
The host address used for USB pairing is different.

```sh
export BTSIXAD_USER='your-login'
export BTSIXAD_EVDEV='controller-address'
```

For controllers missing the SDP identification attributes, add
`export BTSIXAD_USB_DS3='controller-address'` only for a known USB-paired pad.
For controllers that repeatedly pulse Down during a hold, optionally add
`export BTSIXAD_DOWN_FILTER='controller-address'`. After two matching cycles the
filter bridges gaps up to 140 ms. Repeated taps at that cadence can merge.

Start with `sudo service btsixad start`, unplug the cable and press PS.
The new evdev node is accessible to the configured user. It carries input
while the raw HID reader is closed, which can increase battery use. Open a
gamepad-capable site in Firefox, focus the page and press a button.

The BSD SDL backend uses the raw UHID device for input and a separate output
handle for rumble. Bluetooth doubles low-frequency amplitude up to full scale
and adds a minimum large-motor effect for small-motor commands.
Build the mapping helper using the compiler command in `tools/ps3joy-sdl2.c`.
Run it with the controller connected before opening the game. It prints an
SDL_GAMECONTROLLERCONFIG entry or launches a command passed as arguments.

An SDL build with both evdev and UHID can list the same controller twice.
For Wine use a private BSD UHID build with the two SDL patches above and
check the controller list in the game's prefix. Keep the system SDL
library in place for other applications. The evdev layout has six axes
and differs from UHID. Its SDL2 mapping on the tested FreeBSD build is

```text
05006e054c0500006802000001000000,FreeBSD DualShock 3,a:b0,b:b1,x:b3,y:b2,leftshoulder:b4,rightshoulder:b5,back:b8,start:b9,guide:b10,leftstick:b11,rightstick:b12,dpup:b13,dpdown:b14,dpleft:b15,dpright:b16,leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:a2,righttrigger:a5,platform:FreeBSD,
```

To roll back, stop btsixad, restore the saved stock binary and previous
rc configuration, then start the service. Package upgrades can replace
the patched binary. Remove private SDL overrides to restore system SDL.
