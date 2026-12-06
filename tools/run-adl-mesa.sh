#!/bin/sh
# Select this staged native FreeBSD build for one process and its children.
set -eu
[ "$#" -ge 2 ] || { echo "Usage: $0 BUILD-DIRECTORY COMMAND [ARG ...]" >&2; exit 1; }
work=$(CDPATH= cd -- "$1" && pwd)
shift
gl=$(cat "$work/mesa-libs.path")
vk=$(cat "$work/mesa-dri.path")
test -s "$gl/lib/libgallium-26.2.2.so"
test -s "$vk/lib/libvulkan_intel.so"
test -s "$work/intel.json"
exec env LD_LIBMAP_DISABLE=1 LD_LIBRARY_PATH="$gl/lib:$vk/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    LIBGL_DRIVERS_PATH="$vk/lib/dri" VK_DRIVER_FILES="$work/intel.json" \
    "$@"
