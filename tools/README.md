# Build and test tools

Scripts added here must:
- target FreeBSD 15.1 amd64 unless explicitly parameterized;
- run in the foreground (no nohup/background builds);
- stop on errors and print the exact source/object/kernel paths;
- install experimental kernels to a separate directory;
- never overwrite the known-good kernel without explicit user action.

Add scripts only after testing them on the target machine.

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
