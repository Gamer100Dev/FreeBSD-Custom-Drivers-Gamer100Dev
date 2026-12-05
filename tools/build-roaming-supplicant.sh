#!/bin/sh
# Build the FreeBSD base supplicant and its private WPA libraries in scratch.
set -eu
repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
src=$(CDPATH= cd -- "${SRCROOT:-/usr/src}" && pwd)
out=${OUTDIR:-"$repo/build-native"}
mkdir -p "$out"
out=$(CDPATH= cd -- "$out" && pwd)
stage=$(mktemp -d "$out/.wpa.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$stage/usr.sbin" "$stage/contrib"
cp -R "$src/usr.sbin/wpa" "$stage/usr.sbin/"
cp -R "$src/contrib/wpa" "$stage/contrib/"
apply_wpa_patch() {
    # Never reverse a patch that the local FreeBSD tree already contains.
    if ! (cd "$stage" && patch -C -f -R "$1" < "$2") >/dev/null 2>&1; then
        (cd "$stage" && patch -s -f "$1" < "$2")
    fi
}
apply_wpa_patch -p0 "$repo/patches/wpa_supplicant/0001-freebsd-ignore-invalid-global-key-cleanup.patch"
apply_wpa_patch -p1 "$repo/patches/wpa_supplicant/0002-freebsd-same-ess-roaming.patch"
for dir in src wpa_supplicant; do
    env MAKEOBJDIR='${.CURDIR}' make -m "$src/share/mk" -C "$stage/usr.sbin/wpa/$dir" \
        -j "${JOBS:-3}" SRCTOP="$src" OBJTOP="$stage" \
        WPA_DISTDIR="$stage/contrib/wpa" WITHOUT_MAN=yes all
done
"$stage/usr.sbin/wpa/wpa_supplicant/wpa_supplicant" -v
mv -f "$stage/usr.sbin/wpa/wpa_supplicant/wpa_supplicant" "$out/wpa_supplicant"
echo "Built $out/wpa_supplicant"
