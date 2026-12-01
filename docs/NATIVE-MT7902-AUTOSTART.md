The installer enables `mt7902_native_enable` and adds
`ifconfig_wlan1="WPA DHCP"` only if no `ifconfig_wlan1` setting exists. Keep
the matching network credentials in `/etc/wpa_supplicant.conf`. The service
configures only `wlan1`; it does not restart other interfaces.

To select and persist the regulatory country for the physical location, run:

```sh
sudo sh tools/region_selector_wifi.sh wlan1
```

The selector validates the code against the interface's country list and
stores it in `create_args_wlan1`. The MT7902 service passes those creation
arguments to `ifconfig` when it creates `wlan1`, so the setting is restored
at boot. It can also apply the country immediately by briefly taking
`wlan1` down and bringing it back up. The MT7902 installer offers the
selector as an optional interactive step; unattended installs never guess
the country.

Useful controls:
