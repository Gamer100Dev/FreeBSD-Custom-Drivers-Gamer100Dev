#!/bin/sh
# FreeBSD 15.2 amd64, DRM-NATIVE r035 and Desktop Essentials.
set -eu
root=$(CDPATH= cd "$(dirname "$0")/.." && pwd -P)
cd "$root"
suite="$root/freebsd-desktop-essentials"
work=${WORKDIR:-"$root/.stack-build"}
src="$work/src"
stage="$work/stage"
ko="$stage/boot/kernel"
revision=188a89823921121b43c933fdee8060a1775d8dab
target=/boot/kernel.drmnative-r035
export JOBS=${JOBS:-4}
die() { echo "$*" >&2; exit 1; }
as_root() {
    if [ "$(id -u)" = 0 ]; then "$@"
    elif command -v sudo >/dev/null; then sudo "$@"
    elif command -v doas >/dev/null; then doas "$@"
    else die "Use sudo or doas, or run the privileged phases separately as root."
    fi
}
case "$(uname -srm)" in "FreeBSD 15.2-RELEASE"*" amd64") ;; *) die "Requires FreeBSD 15.2-RELEASE amd64";; esac
case "$work" in /*) ;; *) die "WORKDIR must be absolute";; esac
case "$root$work" in *[!A-Za-z0-9_./-]*) die "Use simple paths without spaces";; esac
case "$JOBS" in ''|0*|*[!0-9]*) die "JOBS must be a positive integer";; esac
unprivileged() { [ "$(id -u)" -ne 0 ] || die "Build as a normal user"; }
deps() {
    as_root pkg install git cmake-core ninja kf6-extra-cmake-modules qt6-base qt6-declarative qt6-svg \
        dbus polkit glib desktop-file-utils libxml2 kf6-kirigami kf6-knotifications kf6-kwallet \
        plasma6-libplasma plasma6-powerdevil gpu-firmware-intel-kmod-alderlake gpu-firmware-intel-kmod-tigerlake
}
prepare() {
    unprivileged
    [ ! -e "$src" ] || die "Choose a fresh WORKDIR or resume with build"
    mkdir -p "$work"
    git init -q "$src"
    git -C "$src" fetch --no-tags --depth=1 "${FREEBSD_REMOTE:-https://github.com/freebsd/freebsd-src.git}" "$revision"
    git -C "$src" checkout -q --detach FETCH_HEAD
    [ "$(git -C "$src" rev-parse HEAD)" = "$revision" ] || die "Unexpected source revision"
    "$root/drivers/i915/prepare-kernel.sh" "$src"
    echo "$revision" > "$work/prepared"
}
desktop() {
    unprivileged
    (cd "$suite" && tools/package.sh && tools/verify-packages.sh &&
        ctest --test-dir out/fbsdprofiles --output-on-failure && sh tests/panels.sh)
}
modules() (
    unprivileged
    export SYSDIR="$src/sys" MAKEOBJDIRPREFIX="$work/kmod-obj" STAGE_KMODDIR="$ko"
    export KERNBUILDDIR="${KERNBUILDDIR:-$work/obj$src/amd64.amd64/sys/GENERIC}"
    mkdir -p "$ko" "$MAKEOBJDIRPREFIX"
    sh drivers/i915/build.sh
    unset KERNBUILDDIR
    make -C "$root/drivers/mt7902" obj
    make -C "$root/drivers/mt7902" -j"$JOBS"
    install -m 0555 "$MAKEOBJDIRPREFIX$root/drivers/mt7902/if_mt7902_native.ko" "$ko/"
    cc -Wall -Wextra -Werror -O2 tools/mt7902bt.c -lmd -o "$work/mt7902bt"
    for fw in i915_adlp_dmc_bin i915_adlp_guc_70_bin i915_tgl_huc_bin; do
        install -m 0555 "/boot/modules/$fw.ko" "$ko/"
    done
    # Keep versioned firmware dependencies alongside their aliases.
    for fw in /boot/modules/i915_adlp_dmc_ver*.ko /boot/modules/i915_adlp_guc_70_*.ko /boot/modules/i915_tgl_huc_[0-9]*.ko; do
        if [ -f "$fw" ]; then install -m 0555 "$fw" "$ko/"; fi
    done
)
build() {
    unprivileged
    [ -f "$work/prepared" ] || prepare
    [ "$(cat "$work/prepared")" = "$revision" ] || die "Wrong source tree"
    [ ! -e "$ko/kernel" ] || die "Already staged. Use install or choose a fresh WORKDIR."
    mkdir -p "$work/obj" "$stage/boot"
    (
        export MAKEOBJDIRPREFIX="$work/obj"
        make -C "$src" -j"$JOBS" kernel-toolchain
        make -C "$src" -j"$JOBS" buildkernel KERNCONF=GENERIC
        make -C "$src" -DNO_ROOT DESTDIR="$stage" KERNCONF=GENERIC installkernel
    )
    modules
    desktop
    test -s "$ko/kernel"
    kldxref "$ko"
    (cd "$ko" && sha256 kernel *.ko linker.hints) > "$work/SHA256.kernel"
    (cd "$work" && sha256 mt7902bt) > "$work/SHA256.helper"
    echo "Staged $ko"
}
check_stage() {
    for f in kernel dmabuf.ko ttm.ko drm.ko i915kms.ko linuxkpi.ko linuxkpi_video.ko lindebugfs.ko if_mt7902_native.ko linker.hints; do
        [ -s "$ko/$f" ] || die "Missing $ko/$f"
    done
    (cd "$ko" && sha256 kernel *.ko linker.hints) | cmp "$work/SHA256.kernel" -
    (cd "$suite/packages" && sha256 -c SHA256)
    test -x "$work/mt7902bt"
    (cd "$work" && sha256 -c SHA256.helper)
}
install_stack() {
    [ "$(id -u)" = 0 ] || die "Run install as root"
    check_stage
    [ ! -e "$target" ] && [ ! -L "$target" ] || die "Refusing to overwrite $target"
    for f in "$root"/firmware/mediatek/*.bin "$root"/firmware/mediatek/LICENCE.mediatek; do
        old="/boot/firmware/mediatek/${f##*/}"
        if [ -e "$old" ]; then cmp "$old" "$f" || die "Existing firmware differs: $old"; fi
    done
    for f in /usr/local/libexec/mt7902bt /usr/local/etc/rc.d/mt7902_native; do
        [ ! -e "$f" ] && [ ! -L "$f" ] || die "Preserve existing $f. This installer targets a fresh system."
    done
    for p in fbsdprofiles aquanet; do
        if pkg info -e "$p"; then die "Existing $p package. Use the individual upgrade procedure."; fi
    done
    # Assemble on the boot filesystem and publish only a verified kernel.
    temp=$(mktemp -d /boot/.r035.XXXXXXXX)
    install -m 0555 "$ko/kernel" "$ko"/*.ko "$temp/"
    install -m 0444 "$ko/linker.hints" "$temp/"
    (cd "$temp" && sha256 kernel *.ko linker.hints) | cmp "$work/SHA256.kernel" -
    chmod 0755 "$temp"
    pkg add "$suite/packages/fbsdprofiles-0.1.1.pkg" "$suite/packages/aquanet-0.3.0.pkg"
    DESTDIR='' sh tools/install-mt7902-firmware.sh
    install -m 0555 "$work/mt7902bt" /usr/local/libexec/mt7902bt
    sed 's/mt7902_native_enable:="YES"/mt7902_native_enable:="NO"/' etc/rc.d/mt7902_native > "$temp/mt7902_native.rc"
    install -m 0555 "$temp/mt7902_native.rc" /usr/local/etc/rc.d/mt7902_native
    unlink "$temp/mt7902_native.rc"
    mv "$temp" "$target"
    if service dbus onestatus >/dev/null 2>&1; then
        gdbus call --system -d org.freedesktop.DBus -o /org/freedesktop/DBus -m org.freedesktop.DBus.ReloadConfig
    fi
    echo "Installed $target. Boot default and running services unchanged. See drivers/i915/README.md for activation."
}
case "${1:-help}" in
    deps) deps ;;
    prepare) prepare ;;
    desktop) desktop ;;
    modules) modules ;;
    build) build ;;
    check) check_stage ;;
    install) install_stack ;;
    all) unprivileged; deps; build; as_root env WORKDIR="$work" sh "$root/tools/freebsd-stack.sh" install ;;
    *) echo "Usage: sh tools/freebsd-stack.sh {all|deps|prepare|build|modules|desktop|check|install}"; exit 2 ;;
esac
