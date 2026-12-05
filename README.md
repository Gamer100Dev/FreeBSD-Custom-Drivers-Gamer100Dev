# FreeBSD Custom Drivers — Gamer100Dev

## Driver sources

| Source | Device and interface | Module |
| --- | --- | --- |
| [drivers/mt7902](drivers/mt7902) | MediaTek MT7902 PCIe station/monitor, firmware and WFDMA | `if_mt7902_native` |
| [drivers/mt7902](drivers/mt7902) | Companion USB Bluetooth firmware bootstrap | `ng_ubt_mt7902` |
| [drivers/rtw88/native](drivers/rtw88/native) | Realtek RTL8822BU USB, native net80211 | `if_rtw88_native` |
| [drivers/rtw88/linuxkpi](drivers/rtw88/linuxkpi) | Separate RTW88 LinuxKPI implementation | separate FreeBSD overlay |
| [drivers/ps3joy](drivers/ps3joy) | Wired Sony Sixaxis/DualShock 3, USB ID 054c:0268 | `ps3joy` |

The previous source paths remain available as symlinks. Firmware is under
`firmware/`. Comparison trees are under `vendor/`. See the
[station and controller validation guide](docs/DRIVER-VALIDATION.md) for
the failure mechanisms, build instructions, SDL mapping and on-device checks.

## Native RTW88 driver

The default `main` branch contains the native implementation:

- Kernel driver: `sys/dev/rtw88_native/`
- Module build: `sys/modules/rtw88_native/`
- Linux RTW88 comparison source: `vendor/linux-master/`
- Current implementation notes: `docs/NATIVE-RTW88-STATUS.md`
- Boot and USB hotplug setup: `docs/NATIVE-RTW88-AUTOSTART.md`

The driver binds to the RTL8822BU through the FreeBSD USB PNP table and
provides a native USB transport, firmware download, RTL8822B MAC/PHY
initialization, RX parsing, TX descriptors, and net80211 station/monitor
interfaces. Hardware initialization is deferred out of the kernel USB attach
callback because firmware access requires the root filesystem to be ready.

## Build and install

On the FreeBSD machine, with a matching FreeBSD source tree:

```sh
tools/build-native-module.sh
sudo sh tools/install-native-autostart.sh
```

The installer places `if_rtw88_native.ko` in `/boot/modules`, installs the
rc service and devd hotplug rule, and preserves `ifconfig_wlan0="WPA DHCP"`.
The service creates `wlan0` explicitly on the native `rtw88_nativeN` parent,
then applies the normal WPA/DHCP configuration. Keep network credentials in
`/etc/wpa_supplicant.conf`. Reboot after installing a replacement module.

The rc service loads the module after filesystems are mounted and starts
attached adapters before `netif`; devd handles USB insertion after boot. Once
installed, a manual `sysctl dev.rtw88_native.0.hw_start=1` should not be
required.

## Performance and scope

Ordinary data frames now use firmware rate adaptation instead of being
forced to a fixed 1-Mbps rate. On association, the driver sends the AP's
negotiated legacy CCK/OFDM rate mask to the RTL8822B firmware using RTW88's
RA_INFO H2C command. Management and EAPOL frames keep their robust fixed rates.

This is still not feature-equivalent to Linux RTW88. USB TX aggregation,
HT/VHT MCS rate masks and negotiation, AMPDU, hardware crypto offload, and
complete TX-rate/status feedback remain follow-up work. Build and runtime
validation must be performed on the target FreeBSD kernel and adapter; source
changes alone are not evidence of a successful build or measured speed gain.

## Upstream references

- FreeBSD RTW88 snapshot: `sys/contrib/dev/rtw88/`
- FreeBSD LinuxKPI source: `sys/compat/linuxkpi/common/`
- Linux RTW88 comparison source: `vendor/linux-master/`
- Imported source revisions: `upstream/IMPORT-MANIFEST.md`
