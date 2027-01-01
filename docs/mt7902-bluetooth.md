# MT7902 Bluetooth on FreeBSD 15.2

This setup uses stock ng_ubt, the FreeBSD Bluetooth service and a native
ugen helper. Use it instead of the optional kernel subclass on the tested
IMC 13d3:3579 controller. The Wi-Fi PCI function is independent.

The original USB device attached as ubt0 but timed out on HCI Reset.
The helper checks the USB and silicon IDs, firmware revision, SHA256 and
section bounds before transferring the two downloadable sections. It sets
the endpoint reset option and enables the Bluetooth function through WMT.
Activation uses a longer response window than a normal patch command.
See the [MediaTek USB initialization sequence](https://github.com/torvalds/linux/blob/master/drivers/bluetooth/btmtk.c).

## Reinstall

The firmware must match the pinned image already installed on this host.
Use the copy in firmware/mediatek if restoring an empty system. Run as
root from the repository root with the actual USB Bluetooth unit.

    tools/install-mt7902bt.sh ubt0

The installer checks the firmware without uploading it, installs
/usr/local/libexec/mt7902bt and adds the start_precmd hook in
/etc/rc.conf.d/bluetooth. It refuses to overwrite a different rc snippet.
FreeBSD's existing /etc/devd/bluetooth.conf starts the service on USB
attach. No extra devd rule, loader tunable or kernel module is needed.
Do not start a second firmware loader or run the helper manually while
Bluetooth is in use. If HCI is absent, start and check the service.

    service bluetooth onestart ubt0
    hccontrol -n ubt0hci read_node_state
    hccontrol -n ubt0hci read_local_version_information

State 0x3 and MediaTek HCI 5.2 were observed on r035. The desktop
Bluetooth plugin found seven nearby Classic devices on initial activation
and six after a service stop/start. Cold reboot, suspend/resume, pairing,
BLE and audio profiles remain unverified. Local discoverability stays off.
The AquaNet companion applet currently provides Classic discovery only.

## Remove

Compare the local hook before removing it. Leave unrelated settings alone.

    cmp etc/mt7902bt.rc /etc/rc.conf.d/bluetooth && rm /etc/rc.conf.d/bluetooth
    rm /usr/local/libexec/mt7902bt

Removal affects future starts. Keep the firmware and stock USB driver.
