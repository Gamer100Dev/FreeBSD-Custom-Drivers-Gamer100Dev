# FreeBSD Desktop Essentials

Native C++20 and Qt 6 components for FreeBSD. Power profiles 0.1.1 and AquaNet 0.3.0 (including AquaBlue).
Read [DEVELOPMENT.md](DEVELOPMENT.md) before enabling either service. Leave
the current power manager running until you can test with local console
access. Both packages default to disabled.

![AquaNet on Wayland with mock data](docs/preview.png)

## Build

Run the following from the project directory. Install missing build tools
with administrator privileges. The combined test suite also needs GLib.
For the power service alone omit Plasma, KF6 runtime libraries, Qt SVG and
Qt Declarative.

    pkg install cmake-core ninja kf6-extra-cmake-modules qt6-base dbus polkit glib desktop-file-utils libxml2
    pkg install qt6-declarative qt6-svg kf6-kirigami kf6-knotifications kf6-kwallet plasma6-libplasma

Build and stage under out/ as a regular user. Each build writes a fresh
stage and records its path. Run graphical tests from the desktop session.

    tools/detect-system.sh
    tools/build.sh
    tools/test.sh
    tools/package.sh
    tools/verify-packages.sh

For individual builds use tools/build.sh aquanet or tools/build.sh
fbsdprofiles. Use TYPE=Debug tools/build.sh for debugging. Use JOBS=2
to limit parallelism. Packaging uses the local pkg database to record
dependency versions and needs pkg create. The verification script also
uses desktop-file-validate and xmllint. Rebuild packages on the destination
FreeBSD ABI. Unsigned local packages require a trusted build directory.
The SHA256 file verifies integrity only.

## Installation and safety

Run each installation command independently as root. Check for files
and services from other packages before installation. Back up existing
configuration to a private directory. Do not start a second supplicant,
DHCP client or power controller.

    tools/install.sh aquanet
    tools/install.sh fbsdprofiles
    /usr/local/libexec/aquanetd --probe
    /usr/local/libexec/fbsdprofiles --probe

To opt into network management, confirm the probe sees the expected
supplicant. Keep console access while testing changes. The switch
disconnects or reconnects Wi-Fi association. It does not power down
the radio. Selecting a network will change connectivity. Saved and new
supplicant entries, priorities and removals are session-only. Erase a
remembered KWallet credential separately. Never test on your only remote
connection.

    sysrc aquanetd_enable=YES
    service aquanetd start

Launch AquaNet from KDE's application menu as your normal user. In
Plasma's Add Widgets dialog search for AquaNet or enable it in the
system tray's entries after Plasma discovers the package.

For power management first check the result of the probe. A conflict
blocks startup. Arrange a controlled handoff from powerd or powerdxx
before enabling this service. Do not set both to start at boot. Preserve
the old service's enable setting for rollback. The optional profile
configuration can be created once from the sample.

    cd /usr/local/etc
    test -e freebsd-power-profiles.conf || install -m 600 freebsd-power-profiles.conf.sample freebsd-power-profiles.conf
    sysrc fbsdprofiles_enable=YES
    service fbsdprofiles start

From an active desktop account, verify the KDE battery applet shows all
three choices. Compare selections with the CLI and check the values after
each change. Keep SaverGpuPercent at 0 until testing on a spare console.

    fbsd-powerctl doctor
    fbsd-powerctl capabilities
    fbsd-powerctl list
    fbsd-powerctl get
    fbsd-powerctl set power-saver
    fbsd-powerctl status
    fbsd-powerctl set performance
    fbsd-powerctl diagnose
    fbsd-powerctl set balanced
    fbsd-powerctl restore-defaults

The restore request clears holds, restores startup controls and records
balanced as the next selection. A subsequent balanced selection applies
the configured balanced EPP. Stop the service to leave original settings
in place. AC events do not override PowerDevil. Check /var/log/messages
for errors. A failed rollback requires manual comparison with the saved
values in /var/run/fbsdprofiles-original.json.

## Comparison

Run tools/benchmark.sh 120 once per matched workload and profile, with
three repetitions. Label the printed directories with actual profile,
scene and settings. The script never switches profiles. It samples
endpoints, so it cannot determine transient clocks or wakeup counts.
For a driver verified to avoid waking the GT on reads, set GPU_TELEMETRY=1
to include raw i915_power endpoints. Use counter deltas only within one
driver generation. Ignore invalid and asleep frequency samples. Supply
a second argument with one positive presented frame interval in ms per
line for FPS and slowest-tail statistics. No game is automatically launched.

## Rollback

Return to the original network association before stopping AquaNet.
It never rewrites rc.conf, wpa_supplicant.conf or resolver files.
Stopping it leaves existing supplicant state intact. Remove any transient
profiles through the UI first. Remove the widget from the panel.
Restore the power policy while the service is still running as above.
Then from the project directory as root, for the services you enabled,
restore previous rc settings or delete the entries you added.

    sysrc -x aquanetd_enable
    sysrc -x fbsdprofiles_enable
    tools/uninstall.sh aquanet
    tools/uninstall.sh fbsdprofiles

Re-enable the previous power manager only after confirming fbsdprofiles
has stopped. Configuration, saved profile state and wallet entries are
user data and remain after package removal. No kernel changes are needed.
