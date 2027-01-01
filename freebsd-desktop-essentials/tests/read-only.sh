#!/bin/sh
# Only query the local daemon under an isolated bus. Never request a scan.
set -eu
cd "$(dirname "$0")/.."
exec dbus-run-session -- sh -ec '
export DBUS_SYSTEM_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS
out/all/aquanetd &
p=$!
trap "kill $p" EXIT
sleep 2
if gdbus call --system -d org.freebsd.AquaNet -o /org/freebsd/AquaNet -m org.freebsd.AquaNet.Snapshot |grep -q "devices";then
 echo "PASS snapshot"
else exit 1;fi
ps -p "$p" -o comm,pcpu,rss
'
