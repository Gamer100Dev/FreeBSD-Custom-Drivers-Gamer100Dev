#!/bin/sh
# Build the matched FreeBSD drm-612-kmod port, optionally install its package.
set -eu
install=no
case ${1:-} in --install) install=yes; shift ;; esac
[ "$#" -le 1 ] || { echo "Usage: $0 [--install] [BUILD-BASE]" >&2; exit 1; }
repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ports=${PORTSDIR:-/usr/ports}
port=$ports/graphics/drm-612-kmod
sys=${SYSDIR:-/usr/src/sys}
base=${1:-"$HOME/graphics-kmod-builds"}
fail() { echo "$*" >&2; exit 1; }
[ "$(uname -srm | cut -d' ' -f1,3)" = "FreeBSD amd64" ] || fail "Requires FreeBSD amd64"
case $(uname -r) in 15.1-RELEASE*) ;; *) fail "This patch set targets FreeBSD 15.1-RELEASE";; esac
[ -r "$sys/sys/param.h" ] || fail "Install matching FreeBSD kernel sources or set SYSDIR."
headers=$(awk '$1 == "#define" && $2 == "__FreeBSD_version" {print $3; exit}' "$sys/sys/param.h")
[ "$headers" = "$(sysctl -n kern.osreldate)" ] || fail "Kernel-source ABI differs from the running kernel."
[ "$(make -C "$port" -V '${DRM_KMOD_GH_TAGNAME}')" = drm_v6.12.110_1 ] || fail "Requires the drm_v6.12.110_1 port."
mkdir -p "$base"
base=$(CDPATH= cd -- "$base" && pwd)
work=$(mktemp -d "$base/drm-612.XXXXXXXX")
dist=${DISTDIR:-"$base/distfiles"}
mkdir -p "$dist"
dist=$(CDPATH= cd -- "$dist" && pwd)
portmake() {
    make -C "$port" BATCH=yes SYSDIR="$sys" SRC_BASE="${sys%/sys}" \
        WRKDIRPREFIX="$work/work" DISTDIR="$dist" PACKAGES="$work/packages" "$@"
}
echo "Build directory: $work"
portmake patch
src=$(portmake -V '${WRKSRC}')
# Later patches extend file operations introduced by earlier patches.
(
    cd "$src"
    for patch in "$repo"/patches/drm-612-kmod/*.patch; do
        git apply --no-index -p0 "$patch"
    done
)
portmake package
archive=$(portmake -V '${WRKDIR_PKGFILE}')
test -s "$archive"
for module in i915kms drm dmabuf ttm; do
    pkg query -F "$archive" '%Fp' | grep -q "/$module\.ko$" || fail "Missing $module.ko in package"
done
echo "Kernel module package: $archive"
if [ "$install" = yes ]; then
    if [ "$(id -u)" -eq 0 ]; then
        pkg install -l -N -f -y "$archive"
    elif command -v sudo >/dev/null 2>&1; then
        sudo pkg install -l -N -f -y "$archive"
    elif command -v doas >/dev/null 2>&1; then
        doas pkg install -l -N -f -y "$archive"
    else
        fail "Install as root with: pkg install -l -N -f -y \"$archive\""
    fi
    echo "Installed the matched kernel module set. It takes effect on the next boot."
fi
