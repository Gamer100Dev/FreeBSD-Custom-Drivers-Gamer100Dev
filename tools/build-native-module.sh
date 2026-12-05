#!/bin/sh
# Build outside the kernel source tree. No privileges or installation required.
set -eu
repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
src=$(CDPATH= cd -- "${SRCROOT:-/usr/src}" && pwd)
out=${OUTDIR:-"$repo/build-native"}
if [ "$(uname -s)" != FreeBSD ] || [ ! -f "$src/sys/conf/kmod.mk" ]; then
    echo "Build on FreeBSD with SRCROOT pointing to the matching kernel sources." >&2
    exit 1
fi
mkdir -p "$out"
out=$(CDPATH= cd -- "$out" && pwd)
stage=$(mktemp -d "$out/.kmod.XXXXXXXX")
trap 'rm -rf "$stage"' EXIT
trap 'exit 1' HUP INT TERM
mt="$repo/drivers/mt7902"
rt="$repo/drivers/rtw88/native"
mkdir -p "$stage/sys/dev/mt76/mt7902" "$stage/sys/dev/rtw88_native" "$stage/sys/modules" "$stage/output"
# Copy only driver sources. In-place kmod builds may leave kernel-specific
# objects, option headers and machine include symlinks in a developer checkout.
cp "$mt"/*.c "$mt"/if_mt7902_native.h "$mt"/mt7902_*.h "$stage/sys/dev/mt76/mt7902/"
cp "$rt"/*.c "$rt"/if_rtw88_native.h "$rt"/rtw88_*.h "$stage/sys/dev/rtw88_native/"
for module in rtw88_native mt7902_native ng_ubt_mt7902; do
    mkdir "$stage/sys/modules/$module"
    cp "$repo/sys/modules/$module/Makefile" "$stage/sys/modules/$module/"
done
mkdir "$stage/sys/modules/ps3joy"
cp "$repo/drivers/ps3joy/Makefile" "$repo/drivers/ps3joy/ps3controller.c" "$repo/drivers/ps3joy/ps3_report.h" "$stage/sys/modules/ps3joy/"
build_id=$(git -C "$repo" rev-parse --short=12 HEAD 2>/dev/null || echo source-unversioned)
if [ "$build_id" != source-unversioned ] && ! git -C "$repo" diff --quiet HEAD -- drivers/common drivers/rtw88/native sys/modules/rtw88_native tools/build-native-module.sh; then
    build_id="${build_id}-dirty"
fi
printf '#define RTW88_NATIVE_BUILD_ID "%s"\n' "$build_id" > "$stage/sys/dev/rtw88_native/rtw88_native_build.h"

# Build the generic transport against the same source as its subclasses.
mkdir "$stage/sys/modules/ubt"
cp "$src/sys/modules/netgraph/bluetooth/ubt/Makefile" "$stage/sys/modules/ubt/"
cp "$src/sys/netgraph/bluetooth/drivers/ubt/ng_ubt.c" "$stage/sys/modules/ubt/"
ubt_patch="$repo/patches/ng_ubt/0001-probe-only-hci-interfaces.patch"
ubt_source="$stage/sys/modules/ubt/ng_ubt.c"
if patch -C -f -R "$ubt_source" < "$ubt_patch" >/dev/null 2>&1; then
    : # Matching fix is already in this source tree.
else
    patch -s -f "$ubt_source" < "$ubt_patch"
fi
for module in mt7902_native rtw88_native ubt ng_ubt_mt7902 ps3joy; do
    dir="$stage/sys/modules/$module"
    case "$module" in
        mt7902_native|rtw88_native) name=if_$module ;;
        ubt) name=ng_ubt ;;
        *) name=$module ;;
    esac
    # Match the user's kernel build options if KERNBUILDDIR was supplied.
    make -C "$dir" SRCTOP="$src" SYSDIR="$src/sys" all
    obj=$(make -C "$dir" SRCTOP="$src" SYSDIR="$src/sys" -V .OBJDIR)
    test -s "$obj/$name.ko"
    cp "$obj/$name.ko" "$stage/output/"
done
for file in "$stage"/output/*.ko; do
    mv -f "$file" "$out/"
done
echo "Built if_mt7902_native.ko, if_rtw88_native.ko, ng_ubt.ko, ng_ubt_mt7902.ko and ps3joy.ko in $out"
