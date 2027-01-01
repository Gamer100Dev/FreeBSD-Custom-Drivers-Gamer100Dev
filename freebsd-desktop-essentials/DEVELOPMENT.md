# Development record

## Release scope

FreeBSD 15.2 amd64, Plasma 6.8.4 and Qt 6.12.1. The original preview
test notes below predate the 0.1.1 power service. See the [doctor
guide](docs/power-profiles-doctor.md) for current checks. The power
service was subsequently verified with the native Plasma slider, eight
HWP EPP controls, GuC SLPC limits and a daemon restart.

## Source review

The r035 DRM source is included in this repository. The live sys.class.drm.card0.gt.gt0
rps_max_freq_mhz is a string control. The GT sysfs PM implementation's
__set_max_freq uses intel_rps_set_max_frequency, which dispatches to
intel_guc_slpc_set_max_freq with firmware management. The daemon only
proposes this ceiling with opt-in SaverGpuPercent, validates against the
current floor and RP0 and verifies exact readback. Quantized requests may
be rejected. Balanced and performance return the original ceiling if opted
in. No threshold, boost, MMIO, RC6, telemetry or kernel changes. GPU policy
is unchanged with the shipped defaults. Actual sysctl writes are unverified.

The x86/cpufreq/hwpstate_intel.c sysctl_epp_select interface converts
percentages to hardware values. Each discovered writable integer OID is
handled separately. Default saver, balanced and performance values are
90, 50 and 10. Lack of writable EPP blocks registration. Frequency locking
is deliberately absent. Controls are serialized by the service's main
event loop and bus ownership. A runtime journal stores original values,
the selected base profile is committed with QSaveFile, and holds are volatile.
Recovery does not guard against a second independent sysctl writer.

The installed KDE action plugin contains the modern bus name. The local
ports tree is older (6.7.5) and its battery patch does not establish the
installed build flags. [PowerDevil 6.8.4 source](https://github.com/KDE/powerdevil/blob/v6.8.4/daemon/actions/bundled/powerprofile.cpp)
checks activatable or registered services and reads the Driver and Profile
keys. Both API names use the same policy state. See the [UPower interface](https://upower.pages.freedesktop.org/power-profiles-daemon/gdbus-org.freedesktop.UPower.PowerProfiles.html).
No PowerDevil patch was justified by this inspection. The installation
may advertise an activatable service even when rc.d startup is disabled.

AquaNet uses getifaddrs, the native routing table and PF_ROUTE notifications.
The [supplicant control protocol](https://w1.fi/wpa_supplicant/devel/ctrl_iface_page.html)
supplies scans, signal, network configuration and events. FreeBSD's
contrib/wpa/wpa_supplicant/ctrl_iface.c supports ENABLE_NETWORK with
no-connect. The manager preserves previously enabled alternatives when
selecting a network. It rejects competing NetworkManager ownership.
Secret bytes travel through an anonymous socket pair. The GUI offers
explicit KWallet use. No saved secret is returned by the daemon.
Local bus users can read snapshot identifiers, including nearby network
names, addresses and MACs. Consider a separate read policy on shared hosts.

## Feature acceptance

| Feature group | Status | Evidence or gate |
|---|---|---|
| CMake, independent release builds, staged files and pkg archives | IMPLEMENTED AND VERIFIED | Both manifests parsed, archived file contents matched stage, ldd found no missing dependencies. Clean-machine installation untested. |
| CPU and GPU discovery | IMPLEMENTED AND VERIFIED | Read-only probe on r035, including active conflict |
| Modern and legacy D-Bus profile service and CLI | IMPLEMENTED AND VERIFIED | Private bus with simulated controls, introspection, invalid selection, holds, priority, owner checks, disconnect, manual release signals, property changes, duplicate registration |
| CPU policy, optional GPU saver ceiling, rollback | IMPLEMENTED BUT HARDWARE TEST REQUIRED | Two simulated GPUs, failure injection per control, failed persistence, missing GPU and missing CPU tests passed |
| Profile persistence, recovery journal, devd resume and AC/battery rediscovery | IMPLEMENTED AND COMPILED | Real service lifecycle and hardware hotplug untested. No automatic AC profile switching. |
| rc.d, activation, policy files and Polkit | IMPLEMENTED AND COMPILED | Shell and XML syntax checked. Actual active-session authorization untested. Mock mode bypasses authorization on a private session bus only by intended usage. |
| Plasma power selector | BLOCKED | No live service handoff from powerd. Plugin discovery source inspected. No visible profile change verified. |
| Interface, address, gateway, DHCP ownership, cached Wi-Fi discovery | IMPLEMENTED AND VERIFIED | Private bus with real read-only daemon snapshot and independent native probe. One Wi-Fi socket, one cached network. |
| Scan, session join, hidden join, select, disconnect, reconnect, priority, forget, PSK, SAE, open, KWallet, notifications | IMPLEMENTED BUT HARDWARE TEST REQUIRED | Synthetic command tests, duplicate BSSIDs, escape decoding, invalid credentials, existing profile restoration and failed join cleanup. No live association or wallet changes. |
| Standalone Kirigami UI | IMPLEMENTED AND VERIFIED | Rendered with mock data on Wayland and XWayland at 125% using Qt Quick software rendering. See docs/preview.png. |
| Panel widget, compact states, settings and diagnostics | IMPLEMENTED AND COMPILED | kpackagetool6 identified staged widget. plasmoidviewer imported its QML. Stock desktop containment reported isScreenUiReady error. Tray anchoring, keyboard, dark theme and screen reader behavior still need live validation. |
| Static addressing, DNS writes, Ethernet management, DHCP lifecycle, persistent boot credentials | BLOCKED | Current services own configuration. This build shows status and delegates DHCP to the existing system. No persistent editing or rollback for these resources is implemented. |
| Additional integration | BLOCKED | No KCM, radio power toggle, non-HWP scaling fallback, action plugins, or explicit GPU boost changes. No tests on a second physical adapter or GPU. |
| Performance comparisons | BLOCKED | Endpoint sampler smoke-tested for two seconds. Single daemon startup sample of 24984 KiB RSS and 0.3% CPU is not an idle benchmark. No verified FPS, battery, wakeup or latency improvement. |

## Reproduce

    tools/build.sh
    tools/test.sh
    tools/package.sh
    tools/verify-packages.sh

The final combined CTest run passed 2/2 suites. The combined test script
also launched the unprivileged graphical smoke test successfully. An
isolated session emitted portal FUSE and RealtimeKit warnings. A standalone
mock UI does not validate those portal services. An additional read-only
integration run used sh tests/read-only.sh with a private bus and the
real supplicant. Do not run network mutations on a remote-only connection.

## Outstanding tests and risks

1. Test package installation, rc.d startup, Polkit allow and deny paths
   and removal on a disposable FreeBSD host. Verify both interfaces from
   a normal desktop without the mock bus. Verify kernel EPP readbacks
   and the KDE profile selector after a controlled power-manager handoff.
2. Check saver rounding and recovery with a disposable GPU session.
   Test ACPI resume, devd reconnection, device renumbering, service death
   mid-transaction, and forced rollback failure. Cached originals are keyed
   by OID, not stable hardware identity. Do not enable a GPU cap on a
   hotplug configuration. No GPU starvation diagnosis is implied.
3. Test open, WPA2, WPA3 and hidden associations on a spare link.
   Watch for DHCP failures, supplicant timeouts, profile changes during
   authorization and reconnects. A request accepted by wpa_supplicant
   does not guarantee eventual authentication. Very long network lists
   are refused for selection. Non-UTF-8 SSIDs, some quoted passphrases
   and enterprise credentials need more work. This preview groups APs
   by SSID and cannot disambiguate all same-name security configurations.
4. Implement managed static/DNS configuration with durable backups and
   verified rollback before shipping it. Repeat the matched workload
   matrix and document actual power, frame and latency deltas.

## AquaNet 0.3.0 • 31 December 2026

Supersedes the 0.1.0 staging notes for AquaNet only. The 0.3.0 package
is installed. The active Plasma shell loaded both panel plugins after a
shell-only replacement. Wi-Fi remained connected and Bluetooth reported
ready. No change was made to the power service.

The connection page groups link, address, system DNS and hardware values.
Network settings now has a separate interface picker and recent activity.
The Bluetooth page distinguishes duplicate names by address and uses the
reported device class when available. It retains results while navigating.
Selection exposes information only. Pairing is outside this UI change.

Reproduce with tools/build.sh aquanet followed by tests/panels.sh.
The private-bus offscreen tests exercise mouse selection, synthetic
clipboard data, keyboard activation, Escape and Back. Screenshots in
docs/connection-details.png and docs/bluetooth-list.png use sample data.
The additional common/ui SVGs are original BSD-2-Clause project artwork.
