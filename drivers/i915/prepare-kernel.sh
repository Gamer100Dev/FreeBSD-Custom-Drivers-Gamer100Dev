#!/bin/sh
# Apply only to a disposable, pristine releng/15.2 source checkout.
set -eu
here=$(CDPATH= cd "$(dirname "$0")" && pwd)
cd "${1:?supply a clean FreeBSD source directory}"
test -f sys/amd64/conf/GENERIC
test ! -e sys/kern/fbreclaim.c
(cd "$here" && sha256 -c SHA256.sources >/dev/null)
git apply --check "$here/freebsd-15.2.patch"
git apply "$here/freebsd-15.2.patch"
# GENERIC links the LinuxKPI and firmware providers into the kernel.
# Build their r035 replacements from source instead of relinking old objects.
lkpi=sys/compat/linuxkpi/common/src
install -m 644 "$here"/source/interop/linux_*.c "$lkpi/"
install -m 644 "$here"/source/interop/subr_firmware.c sys/kern/
install -m 644 "$here"/source/reclaim/*.c "$here"/source/reclaim/*.h sys/kern/
install -m 644 "$here"/source/reclaim/*.h "$lkpi/"
printf '\nkern/fbreclaim.c standard\nkern/fb_range.c standard\n' >> sys/conf/files
