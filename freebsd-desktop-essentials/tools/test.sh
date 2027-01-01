#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
[ "$(id -u)" != 0 ] || { echo "Use your desktop account"; exit 1; }
ctest --test-dir out/all --output-on-failure
export QML_IMPORT_PATH="$(cat out/all/stage.path)/usr/local/lib/qt6/qml"
dbus-run-session -- sh -ec '
export DBUS_SYSTEM_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS QT_QUICK_BACKEND=software
out/all/aquanetd --mock &
p=$!
trap "kill $p" EXIT
sleep .3
out/all/aquanet --smoke
'
