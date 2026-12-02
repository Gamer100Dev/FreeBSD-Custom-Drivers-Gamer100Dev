# Build and test tools

Scripts added here must:
- target FreeBSD 15.1 amd64 unless explicitly parameterized;
- run in the foreground (no nohup/background builds);
- stop on errors and print the exact source/object/kernel paths;
- install experimental kernels to a separate directory;
- never overwrite the known-good kernel without explicit user action.

Add operational scripts only after testing them on the target machine. Diagnostic
helpers that have not completed hardware validation must be explicitly marked
experimental and must fail safely when their prerequisites are not met.

## Wi-Fi regulatory country

Use `region_selector_wifi.sh` to choose the country where the computer is
physically being used and save it in `/etc/rc.conf`:

```sh
sudo sh tools/region_selector_wifi.sh wlan1
```

The script validates the country against the interface's FreeBSD country list,
preserves other `create_args_wlanN` options, and writes the selected country
to `create_args_wlanN`. It can also apply the setting immediately; doing so
briefly brings the wireless interface down and back up, disconnecting it.
If immediate application is declined, the setting takes effect when the
wireless interface is recreated or at the next boot.

The MT7902 autostart installer offers this as an optional interactive step.
It never chooses a country automatically: select the country that matches
the computer's actual location, not the router or the access point.

## MT7902 scan and WPA diagnostics

Use `mt7902-diagnose.sh` to capture one real scan / authentication / WPA
association attempt on the native MT7902 VAP. This helper is experimental and
still requires validation on the target MT7902 hardware.

Run it as root, selecting the VAP whose parent is `mt7902_nativeN`:

```sh
sudo sh tools/mt7902-diagnose.sh wlan1 /etc/wpa_supplicant.conf 180
```

The collector checks that the interface is an MT7902 VAP, confirms firmware
startup, raises the interface and verifies its administrative `UP` flag,
enables MT7902 RX and net80211 diagnostics, then runs `wpa_supplicant` in the
foreground while logging to a file. It refuses to start a second supplicant
for the same VAP and restores the previous RX debug level on exit.

The output archive is written under `/var/tmp/mt7902-diag-*.tar.gz`. The WPA
configuration file is not copied. Review the WPA log for network identifiers
before sharing the archive. Do not select the working RTW88 `wlan0`.
