#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
case "${1:-all}" in
 all) a=ON; p=ON;;
 aquanet) a=ON; p=OFF;;
 fbsdprofiles) a=OFF; p=ON;;
 *) exit 2;;
esac
b="out/${1:-all}"
cmake -S . -B "$b" -G Ninja -DAQUA="$a" -DPOWER="$p" -DCMAKE_BUILD_TYPE="${TYPE:-Release}" -DCMAKE_INSTALL_PREFIX=/usr/local
cmake --build "$b" -j "${JOBS:-3}"
stage=$(mktemp -d "$PWD/$b/stage.XXXXXX")
DESTDIR="$stage" cmake --install "$b"
chmod 755 "$stage"
echo "$stage" > "$b/stage.path"
