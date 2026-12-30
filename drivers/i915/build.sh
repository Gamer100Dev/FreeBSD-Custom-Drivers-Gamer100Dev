#!/bin/sh
# Build the four graphics modules in a separate object tree on FreeBSD.
set -eu
cd "$(dirname "$0")"
export SYSDIR="${SYSDIR:-/usr/src/sys}"
export MAKEOBJDIRPREFIX="${MAKEOBJDIRPREFIX:-$PWD/obj}"
export KMODS="dmabuf ttm drm i915"
test -f "$SYSDIR/sys/sx_chain.h" || { echo "Apply freebsd-15.2.patch to the matching kernel sources first." >&2; exit 1; }
sha256 -c SHA256.sources >/dev/null
mkdir -p "$MAKEOBJDIRPREFIX"
cd source
make obj
make -j"${JOBS:-4}"
for module in dmabuf ttm drm i915kms; do
    sha256 "$MAKEOBJDIRPREFIX$PWD/${module%kms}/$module.ko"
done
