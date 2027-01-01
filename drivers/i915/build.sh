#!/bin/sh
# Keep all external module objects separate from kernel and module sources.
set -eu
cd "$(dirname "$0")"
export SYSDIR="${SYSDIR:-/usr/src/sys}"
export MAKEOBJDIRPREFIX="${MAKEOBJDIRPREFIX:-$PWD/obj}"
kernel=${KERNBUILDDIR:?set KERNBUILDDIR to the matching GENERIC object directory}
test -s "$kernel/opt_global.h"
grep -q 'DEV_ACPI 1' "$kernel/opt_acpi.h"
unset KERNBUILDDIR MODULE_TIED
test -f "$SYSDIR/sys/sx_chain.h" || { echo "Run prepare-kernel.sh first" >&2; exit 1; }
sha256 -c SHA256.sources >/dev/null
mkdir -p "$MAKEOBJDIRPREFIX"
for pair in dmabuf:dmabuf ttm:ttm drm:drm i915:i915kms interop:linuxkpi video:linuxkpi_video debug:lindebugfs; do
    # r035 builds only the three kernel providers with GENERIC options.
    if [ "$pair" = interop:linuxkpi ]; then
        export KERNBUILDDIR="$kernel" MODULE_TIED=yes
        export MAKEOBJDIRPREFIX="$MAKEOBJDIRPREFIX/tied"
        mkdir -p "$MAKEOBJDIRPREFIX"
    fi
    dir="$PWD/source/${pair%:*}"
    make -C "$dir" obj
    make -C "$dir" -j"${JOBS:-4}"
    file="$MAKEOBJDIRPREFIX$dir/${pair#*:}.ko"
    test -s "$file"
    sha256 "$file"
    if [ -n "${STAGE_KMODDIR:-}" ]; then
        install -m 0555 "$file" "$STAGE_KMODDIR/"
    fi
done
