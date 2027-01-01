#!/bin/sh
# Build the FreeBSD port with the DS3 patch. Does not install or restart anything.
set -eu
repo=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
src=btsixad-0.1.1
archive=$src.tar.gz
sum=b932a6446fc63b5b72e24a76d77dea5d317c5c382032fcb2a9882da24fc2aece
work=$(mktemp -d "${TMPDIR:-/tmp}/ds3-build.XXXXXXXX")
trap 'rm -rf "$work"' EXIT
if [ "$#" -gt 0 ]; then
    cp "$1" "$work/$archive"
elif [ -r "/usr/ports/distfiles/$archive" ]; then
    cp "/usr/ports/distfiles/$archive" "$work/$archive"
else
    fetch -o "$work/$archive" "https://distcache.FreeBSD.org/ports-distfiles/$archive" ||
        fetch -o "$work/$archive" "http://althenia.net/files/$archive"
fi
sha256 -c "$sum" "$work/$archive"
tar xf "$work/$archive" -C "$work"
(
    cd "$work/$src"
    patch -p1 < "$repo/patches/btsixad/0001-dualshock3-freebsd.patch"
    make -C btsixad
)
install -m 555 "$work/$src/btsixad/btsixad" ./btsixad-ds3
