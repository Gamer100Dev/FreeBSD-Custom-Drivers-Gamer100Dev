# FreeBSD Custom Drivers — Gamer100Dev

FreeBSD kernel drivers for Intel Alder Lake graphics, MediaTek MT7902 Wi-Fi and Bluetooth, Realtek RTL8822BU USB Wi-Fi, and wired Sony Sixaxis/DualShock 3 controllers.

## Latest tested Intel graphics build

[DRM-NATIVE r042](drivers/i915/r042) includes the five graphics modules, matching source patches, tests and checksums for the FreeBSD 15.2 amd64 build. The integrated installer below still builds r035.

## Build and install r035 with Desktop Essentials

On a fresh FreeBSD 15.2-RELEASE amd64 installation with Git and sudo or doas, run as a regular user from the repository root.

```sh
sh tools/freebsd-stack.sh all
```

This builds the custom GENERIC kernel, Intel graphics, MT7902 Wi-Fi and Bluetooth support, and [Desktop Essentials](freebsd-desktop-essentials) with the power daemon, AquaNet and AquaBlue. Read the [hardware requirements, trial boot and recovery steps](drivers/i915/README.md) before installing. Other devices below have separate installers.

## Drivers

| Device | FreeBSD module | Source | Setup |
| --- | --- | --- | --- |
| MediaTek MT7902 PCIe Wi-Fi | `if_mt7902_native` | [MT7902 driver](drivers/mt7902) | [Wi-Fi setup](docs/NATIVE-MT7902-AUTOSTART.md) |
| MediaTek MT7902 companion USB Bluetooth | `ng_ubt` with `mt7902bt` | [Firmware helper](tools/mt7902bt.c) | [Bluetooth setup](docs/mt7902-bluetooth.md) |
| Realtek RTL8822BU USB Wi-Fi (`0bda:b812`) | `if_rtw88_native` | [Native RTW88 driver](drivers/rtw88/native) | [Boot and USB hotplug](docs/NATIVE-RTW88-AUTOSTART.md) |
| Wired Sony Sixaxis/DualShock 3 (`054c:0268`) | `ps3joy` | [PS3 controller driver](drivers/ps3joy) | [Input checks and SDL2 setup](docs/DRIVER-VALIDATION.md#wired-sony-controller) |
| Bluetooth DualShock 3 | patched btsixad | [Build helper](tools/build-btsixad.sh) | [Firefox, Wine and rumble](docs/ROAMING-AND-CONTROLLERS.md#dualshock-3-over-bluetooth-with-firefox-and-wine) |

The [RTW88 LinuxKPI implementation](drivers/rtw88/linuxkpi) is also available for comparison. The previous driver paths remain accessible through symlinks.

## Wi-Fi recovery and controller input

[Driver commit `3ae0a13`](https://github.com/Gamer100Dev/FreeBSD-Custom-Drivers-Gamer100Dev/commit/3ae0a132ca0f92b051a45158769c1debd4622222) contains the fixes and the move into `drivers/`.

- **MT7902** could stop transmitting after 2,047 frames on FreeBSD's amd64 bounce DMA backend. In the kernel regression test, the original driver reclaimed zero descriptors. The fix reclaimed 6,141 across two ring wraps and left the queue empty. [Reclaim test](tests/mt7902_reclaim)
- **RTL8822BU** can now wait for a busy radio to return to the associated AP's channel after scanning. Voice and video frames use the transmit queue selected by their on-air QoS priority. [RTW88 changes and hardware checks](docs/DRIVER-VALIDATION.md#native-rtl8822bu)
- **Wired PS3 controllers** now keep delivering evdev input when a raw-HID reader closes. Square and Triangle map to West and North, and both analog triggers are available through raw HID. [SDL2 mapping helper](tools/ps3joy-sdl2.c)

All four modules built, loaded and unloaded on FreeBSD 15.1-RELEASE amd64 in a VM. The controller checks covered FreeBSD HID decoding and an SDL2 virtual gamepad. Physical Wi-Fi reconnects and controller input on the target PC still need verification. [Recorded results](docs/DRIVER-VALIDATION.md#recorded-results)

## Build on FreeBSD

From the repository root, build against the source tree matching the running kernel. The five modules are written to `build-native/`.

```sh
SRCROOT=/usr/src sh tools/build-native-module.sh
```

For an existing installation, the [replacement and rollback guide](docs/DRIVER-VALIDATION.md#build-and-switch-an-existing-installation) covers backing up installed modules and switching to the new build.

## Roaming, Bluetooth attach and PS3 rumble

The MT7902 now ignores missing antenna measurements during AP selection. The build also produces a corrected generic Bluetooth transport for composite adapters. Wired DualShock 3 output is available to HID applications, with an SDL2 BSD backend patch for games. The setup guide includes the optional roaming supplicant, a motor test and verified USB programming of the pad’s Bluetooth host address. [Build, activation and pairing](docs/ROAMING-AND-CONTROLLERS.md)

## Native RTW88 installation and capabilities

For a first installation of the RTL8822BU after building, run:

```sh
sudo sh tools/install-native-autostart.sh
```

The installer places `if_rtw88_native.ko` in `/boot/modules` and installs the rc service and devd hotplug rule. The service runs after filesystems are mounted so it can load firmware. It starts the adapter before `netif`, creates `wlan0` on the native `rtw88_nativeN` parent and uses the normal WPA/DHCP configuration. Keep network credentials in `/etc/wpa_supplicant.conf`.

The native driver supports station and monitor interfaces. On association it sends the AP's negotiated legacy CCK/OFDM rate mask to firmware for data-rate selection. Management and EAPOL frames retain conservative fixed rates. USB TX aggregation, HT/VHT negotiation, AMPDU, hardware crypto offload and full transmit-status feedback remain open work. [Native RTW88 implementation status](docs/NATIVE-RTW88-STATUS.md)

## Intel Alder Lake graphics

[DRM-NATIVE r035 for FreeBSD 15.2 amd64](drivers/i915/README.md) includes the matching kernel changes and seven graphics and compatibility modules. Keep the 15.1 overlay separate.

Build native Mesa 26.2.2 with Intel Iris and ANV fixes. Stud can also opt into a GLSL 1.50 compatibility setting that compiled all 272 captured vertex shaders. [Source findings and FreeBSD build instructions](docs/ALDER-LAKE-MESA.md)

The FreeBSD 15.1 i915 overlay fixes GGTT coverage, native GEM and PRIME mappings, firmware page writes and frontbuffer teardown. The DRM package and optional base LinuxKPI DMA change have separate build instructions. [Kernel changes, installation and rollback](docs/ALDER-LAKE-DRM.md)

## Source references

- [Firmware files](firmware)
- [FreeBSD LinuxKPI compatibility code](sys/compat/linuxkpi/common)
- [Linux RTW88 comparison source](vendor/linux-master)
- [Imported source revisions](upstream/IMPORT-MANIFEST.md)
