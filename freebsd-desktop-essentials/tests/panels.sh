#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
[ "$(id -u)" != 0 ] || exit 1
export STAGE="$(cat out/${1:-aquanet}/stage.path)/usr/local"
exec dbus-run-session -- sh -ec '
export DBUS_SYSTEM_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software
"$STAGE/libexec/aquanetd" --mock &
p=$!
trap "kill $p" EXIT
sleep .3
/usr/local/lib/qt6/bin/qmltestrunner -import "$STAGE/lib/qt6/qml" -input tests/tst_panels.qml
'
