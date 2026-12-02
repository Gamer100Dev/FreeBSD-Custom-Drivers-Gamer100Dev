#!/bin/sh
#
# Capture one MT7902 station scan / WPA association attempt on FreeBSD.
# Run as root. This intentionally targets a VAP whose parent is mt7902_nativeN.
#
# Usage:
#   sudo sh tools/mt7902-diagnose.sh [wlan-interface] [wpa-config] [seconds]
#
# The script does not copy or print the WPA configuration file. WPA debug
# output is written with a restrictive umask; review it before sharing.

umask 077

IFACE=${1:-wlan1}
CONF=${2:-/etc/wpa_supplicant.conf}
DURATION=${3:-180}
SYSCTL_NODE=${MT7902_SYSCTL:-dev.mt7902_native.0}
OUT="/var/tmp/mt7902-diag-$(date +%Y%m%d-%H%M%S)"
WPA_PID=
OLD_RX_DEBUG=
WLANDebug_ENABLED=0

log()
{
	printf '%s\n' "$*"
}

die()
{
	log "ERROR: $*"
	exit 1
}

need_command()
{
	command -v "$1" >/dev/null 2>&1 || die "required command not found: $1"
}

restore_diagnostics()
{
	if [ -n "$WPA_PID" ]; then
		kill -TERM "$WPA_PID" >/dev/null 2>&1 || true
		wait "$WPA_PID" >/dev/null 2>&1 || true
		WPA_PID=
	fi
	if [ -n "$OLD_RX_DEBUG" ]; then
		sysctl "${SYSCTL_NODE}.rx_debug=$OLD_RX_DEBUG" >/dev/null 2>&1 || true
		OLD_RX_DEBUG=
	fi
	if [ "$WLANDebug_ENABLED" -eq 1 ]; then
		wlandebug -i "$IFACE" -scan -auth -assoc -state -input -output -node \
		    >/dev/null 2>&1 || true
		WLANDebug_ENABLED=0
	fi
}

trap restore_diagnostics 0
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

[ "$(id -u)" -eq 0 ] || die "run as root: sudo sh tools/mt7902-diagnose.sh $IFACE"
case "$DURATION" in
	''|*[!0-9]*) die "duration must be an integer number of seconds" ;;
esac
[ "$DURATION" -ge 30 ] && [ "$DURATION" -le 900 ] ||
    die "duration must be between 30 and 900 seconds"

need_command ifconfig
need_command sysctl
need_command wlandebug
need_command wpa_supplicant
need_command wpa_cli
need_command pciconf
need_command devinfo
need_command dmesg
need_command netstat
need_command tar
[ -r "$CONF" ] || die "WPA config is not readable: $CONF"

mkdir -p "$OUT" || die "cannot create $OUT"
log "MT7902 diagnostic directory: $OUT"
log "Interface: $IFACE; WPA config: $CONF; capture duration: ${DURATION}s"

if ! ifconfig "$IFACE" >"$OUT/interface-before.txt" 2>&1; then
	die "cannot inspect interface $IFACE; see $OUT/interface-before.txt"
fi
if ! grep -Eq 'parent interface: mt7902_native[0-9]+' "$OUT/interface-before.txt"; then
	die "$IFACE is not a VAP parented by mt7902_nativeN; refusing to test another radio"
fi

HW_START=$(sysctl -n "${SYSCTL_NODE}.hw_start" 2>/dev/null) ||
    die "cannot read ${SYSCTL_NODE}.hw_start; set MT7902_SYSCTL if the unit is not .0"
[ "$HW_START" = "1" ] || die "firmware is not started (${SYSCTL_NODE}.hw_start=$HW_START)"
OLD_RX_DEBUG=$(sysctl -n "${SYSCTL_NODE}.rx_debug" 2>/dev/null) ||
    die "cannot read ${SYSCTL_NODE}.rx_debug"

# Do not disrupt a supplicant already managing this same VAP.
if ps -axo command | grep -E "[w]pa_supplicant.*(-i[[:space:]]+$IFACE|--interface=$IFACE)" >/dev/null 2>&1; then
	die "a wpa_supplicant already appears to manage $IFACE; stop only that instance before retrying"
fi

uname -a >"$OUT/uname.txt" 2>&1
date >"$OUT/date.txt" 2>&1
pciconf -lv >"$OUT/pci.txt" 2>&1
devinfo -rv >"$OUT/devinfo.txt" 2>&1
dmesg -a >"$OUT/dmesg-before.txt" 2>&1
sysctl "$SYSCTL_NODE" >"$OUT/driver-sysctl-before.txt" 2>&1
netstat -ibdnW >"$OUT/network-counters-before.txt" 2>&1

# Raise the selected VAP and fail loudly if the administrative UP bit did not
# stick. The uploaded 2026-12-02 capture had wlan1 DOWN in both snapshots.
if ! sysctl "${SYSCTL_NODE}.rx_debug=3" >"$OUT/rx-debug-enable.txt" 2>&1; then
	die "could not enable MT7902 RX diagnostics; see $OUT/rx-debug-enable.txt"
fi
if wlandebug -i "$IFACE" +scan +auth +assoc +state +input +output +node \
    >"$OUT/wlandebug-enable.txt" 2>&1; then
	WLANDebug_ENABLED=1
else
	log "WARNING: wlandebug could not enable every requested flag; see $OUT/wlandebug-enable.txt"
fi

if ! ifconfig "$IFACE" up >"$OUT/ifconfig-up.txt" 2>&1; then
	die "ifconfig $IFACE up failed; see $OUT/ifconfig-up.txt"
fi
sleep 1
ifconfig "$IFACE" >"$OUT/interface-up.txt" 2>&1
if ! grep -Eq 'flags=.*<[^>]*UP([,>])' "$OUT/interface-up.txt"; then
	die "$IFACE did not enter administrative UP state; see $OUT/interface-up.txt"
fi

# Run the supplicant in the foreground as a child of this script. This avoids
# daemonization hiding startup errors; -f records the complete WPA state trace.
log "Starting foreground wpa_supplicant; do not close this terminal."
wpa_supplicant -dd -t -i "$IFACE" -c "$CONF" \
    -f "$OUT/wpa.log" >"$OUT/wpa-launch.txt" 2>&1 &
WPA_PID=$!
printf '%s\n' "$WPA_PID" >"$OUT/wpa-process.pid"
sleep 3
if ! kill -0 "$WPA_PID" >/dev/null 2>&1; then
	wait "$WPA_PID"
	WPA_RC=$?
	WPA_PID=
	die "wpa_supplicant exited during startup (status $WPA_RC); inspect $OUT/wpa-launch.txt and $OUT/wpa.log"
fi

log "Capturing for $DURATION seconds. A failed association/disconnection should remain in wpa.log and dmesg-after.txt."
sleep "$DURATION"

# Snapshot the VAP, scan cache, station table, supplicant control state and
# hardware counters before stopping the test supplicant.
ifconfig -v "$IFACE" >"$OUT/interface-after.txt" 2>&1
ifconfig "$IFACE" list scan >"$OUT/scan-results.txt" 2>&1
ifconfig "$IFACE" list sta >"$OUT/stations.txt" 2>&1
wpa_cli -i "$IFACE" status >"$OUT/wpa-status.txt" 2>&1
wpa_cli -i "$IFACE" scan_results >"$OUT/wpa-scan-results.txt" 2>&1
dmesg -a >"$OUT/dmesg-after.txt" 2>&1
sysctl "$SYSCTL_NODE" >"$OUT/driver-sysctl-after.txt" 2>&1
netstat -ibdnW >"$OUT/network-counters-after.txt" 2>&1
ps -auxww | grep '[w]pa_supplicant' >"$OUT/wpa-processes.txt" 2>&1

# Restore the debug level and stop only the supplicant started above.
restore_diagnostics
trap - 0 HUP INT TERM

tar -czf "$OUT.tar.gz" -C /var/tmp "$(basename "$OUT")" ||
    die "could not create archive $OUT.tar.gz"
log "Capture complete: $OUT.tar.gz"
log "The WPA config was not copied. Review wpa.log for any sensitive network identifiers before sharing."
exit 0
