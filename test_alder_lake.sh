#!/bin/sh
# Safe, minimal Linuxulator DRM sysfs compatibility overlay for Intel i915.
# Run on the FreeBSD host as root.
#
#   sh test_alder_lake-audited.sh           apply
#   sh test_alder_lake-audited.sh status    inspect without changing anything
#   sh test_alder_lake-audited.sh teardown  remove only links/files owned here
#   sh test_alder_lake-audited.sh trace CMD [ARGS...]
#
# This exposes PCI/DRM sysfs metadata for already-existing /dev/dri nodes.
# It does NOT create a DRM device, implement DRM ioctls, or provide Linux i915.

set -eu

MROOT=/compat/linux
SYS="$MROOT/sys"
OVERLAY="$SYS/.mocktail-drm-v2"
OVL_GUEST=/sys/.mocktail-drm-v2
MARKER="$OVERLAY/.mocktail-drm-overlay-owner"
STATE="$OVERLAY/.state"
GPU_VENDOR=8086
GPU_DEVICE=46b3
DRIVER_NAME=i915

fail() { echo "ERROR: $*" >&2; exit 1; }
info() { echo "[drm-overlay] $*"; }

[ "$(id -u)" -eq 0 ] || fail "Run this script as root on the FreeBSD host."
[ -d "$MROOT" ] || fail "Linuxulator root not found: $MROOT"
[ -d "$SYS" ] || fail "Linuxulator sysfs root not found: $SYS"

MODE=${1:-apply}

# Trace mode is independent of overlay setup.
if [ "$MODE" = trace ]; then
    shift
    [ "$#" -gt 0 ] || fail "usage: $0 trace CMD [ARGS...]"
    KTR=/tmp/mocktail-drm-trace.ktr
    DUMP=/tmp/mocktail-drm-trace.kdump
    OUT=/tmp/mocktail-drm-missing.txt
    rm -f "$KTR"
    info "Running command under ktrace; stop the application when finished."
    ktrace -d -i -t cn -f "$KTR" "$@" || true
    kdump -f "$KTR" > "$DUMP"
    awk '
      / NAMI +"/ { p=$0; sub(/^.*NAMI +"/,"",p); sub(/"$/,"",p); path[$1]=p; next }
      / RET / { if (($1 in path) && ($0 ~ /errno -?2 /)) print path[$1]; delete path[$1] }
    ' "$DUMP" | grep -E '^(/sys|/dev|/proc|/etc/(drirc|vulkan|glvnd)|/usr/share/(vulkan|glvnd|drirc))' \
      | sort | uniq -c | sort -rn > "$OUT" || true
    info "Missing-path report: $OUT"
    head -80 "$OUT" 2>/dev/null || true
    exit 0
fi

# /sys/devices is a symlink in this Linuxulator setup. Resolve only the
# known, local backing target; never replace the symlink itself.
get_sys_devices_host_path() {
    if [ -L "$SYS/devices" ]; then
        target=$(readlink "$SYS/devices")
        case "$target" in
            .sys/devices) SYS_DEVICES="$SYS/.sys/devices" ;;
            *) fail "Unexpected $SYS/devices symlink target: $target" ;;
        esac
        [ -d "$SYS/.sys" ] || fail "Expected backing directory $SYS/.sys is missing."
    elif [ -d "$SYS/devices" ] || [ ! -e "$SYS/devices" ]; then
        SYS_DEVICES="$SYS/devices"
    else
        fail "Expected directory or supported symlink at $SYS/devices"
    fi
}

# Read state only from an overlay carrying our ownership marker.
load_state() {
    [ -f "$MARKER" ] || fail "No owned overlay at $OVERLAY; refusing to remove or overwrite it."
    [ "$(cat "$MARKER")" = "mocktail-drm-overlay-v2" ] || fail "Overlay ownership marker is invalid."
    [ -f "$STATE" ] || fail "Overlay state file is missing."
    PCI_SLOT=$(awk -F= '$1=="PCI_SLOT" {print $2}' "$STATE")
    DRM_MAJOR=$(awk -F= '$1=="DRM_MAJOR" {print $2}' "$STATE")
    CARD_MINOR=$(awk -F= '$1=="CARD_MINOR" {print $2}' "$STATE")
    RENDER_MINOR=$(awk -F= '$1=="RENDER_MINOR" {print $2}' "$STATE")
    DRIVER_UEVENT_CREATED=$(awk -F= '$1=="DRIVER_UEVENT_CREATED" {print $2}' "$STATE")
    [ -n "$DRIVER_UEVENT_CREATED" ] || DRIVER_UEVENT_CREATED=0
    [ -n "$PCI_SLOT" ] && [ -n "$DRM_MAJOR" ] && [ -n "$CARD_MINOR" ] && [ -n "$RENDER_MINOR" ] || fail "Invalid overlay state."
}

remove_link_if_expected() {
    path=$1 expected=$2
    if [ -L "$path" ]; then
        current=$(readlink "$path")
        [ "$current" = "$expected" ] && rm -f "$path"
    fi
}

if [ "$MODE" = teardown ]; then
    load_state
    get_sys_devices_host_path
    PCI_DEV_GUEST="/sys/devices/pci0000:00/$PCI_SLOT"

    for name_minor in "card0:$CARD_MINOR" "renderD$RENDER_MINOR:$RENDER_MINOR"; do
        name=${name_minor%%:*}
        minor=${name_minor#*:}
        obj="$PCI_DEV_GUEST/drm/$name"
        remove_link_if_expected "$SYS/class/drm/$name" "$obj"
        remove_link_if_expected "$SYS/dev/char/$DRM_MAJOR:$minor" "$obj"
    done

    remove_link_if_expected "$SYS_DEVICES/pci0000:00/$PCI_SLOT" "$OVL_GUEST/devices/$PCI_SLOT"
    remove_link_if_expected "$SYS/bus/pci/devices/$PCI_SLOT" "$PCI_DEV_GUEST"
    remove_link_if_expected "$SYS/bus/pci/drivers/$DRIVER_NAME/$PCI_SLOT" "$PCI_DEV_GUEST"

    if [ "$DRIVER_UEVENT_CREATED" = 1 ] && [ -f "$SYS/bus/pci/drivers/$DRIVER_NAME/uevent" ] && \
       [ "$(cat "$SYS/bus/pci/drivers/$DRIVER_NAME/uevent")" = "DRIVER=$DRIVER_NAME" ]; then
        rm -f "$SYS/bus/pci/drivers/$DRIVER_NAME/uevent"
    fi

    # Keep pre-existing sysfs root directories and /sys/devices symlink intact.
    # Empty directories are harmless and may be shared by other compatibility code.
    rm -rf "$OVERLAY"
    info "Removed the v2 overlay and its matching symlinks. Existing /sys roots were preserved."
    exit 0
fi

[ "$MODE" = apply ] || [ "$MODE" = status ] || fail "Unknown mode: $MODE"

# Confirm the GPU from pciconf and derive its PCI BDF.
PCI_LINE=$(pciconf -lv 2>/dev/null | awk '
  /^vgapci[0-9]+@pci[0-9]+:[0-9]+:[0-9]+:[0-9]+:/ && /vendor=0x8086/ && /device=0x46b3/ { print; exit }
')
[ -n "$PCI_LINE" ] || fail "Intel GPU 8086:46b3 was not found by pciconf."
PCI_LOC=$(printf '%s\n' "$PCI_LINE" | sed -E 's/^[^@]+@pci([0-9]+):([0-9]+):([0-9]+):([0-9]+):.*/\1 \2 \3 \4/')
set -- $PCI_LOC
[ "$#" -eq 4 ] || fail "Could not parse PCI location from: $PCI_LINE"
DOMAIN=$1 BUS=$2 SLOT=$3 FUNC=$4
PCI_SLOT=$(printf '%04x:%02x:%02x.%x' "$DOMAIN" "$BUS" "$SLOT" "$FUNC")
PCI_SELECTOR="pci$DOMAIN:$BUS:$SLOT:$FUNC"

get_hex_field() {
    printf '%s\n' "$PCI_LINE" | sed -nE "s/.*$1=0x([[:xdigit:]]+).*/\\1/p"
}
REV=$(get_hex_field rev)
CLASS=$(get_hex_field class)
SUBV=$(get_hex_field subvendor)
SUBD=$(get_hex_field subdevice)
[ -n "$REV" ] && [ -n "$CLASS" ] && [ -n "$SUBV" ] && [ -n "$SUBD" ] || fail "Could not read PCI revision/class/subsystem IDs from pciconf."

# Resolve the Linuxulator's actual device nodes and read their major/minor.
for node in /dev/dri/card0 /dev/dri/renderD128; do
    chroot "$MROOT" test -c "$node" || fail "$MROOT$node is not a character device."
done
render_dev=$(chroot "$MROOT" /usr/bin/stat -Lc '%t:%T' /dev/dri/renderD128 2>/dev/null) || fail "Cannot stat Linux render node."
card_dev=$(chroot "$MROOT" /usr/bin/stat -Lc '%t:%T' /dev/dri/card0 2>/dev/null) || fail "Cannot stat Linux card node."
hex_to_dec() { printf '%d' "$((0x$1))"; }
DRM_MAJOR=$(hex_to_dec "${render_dev%%:*}")
RENDER_MINOR=$(hex_to_dec "${render_dev#*:}")
CARD_MAJOR=$(hex_to_dec "${card_dev%%:*}")
CARD_MINOR=$(hex_to_dec "${card_dev#*:}")
[ "$CARD_MAJOR" = "$DRM_MAJOR" ] || fail "card0 and renderD128 have different DRM majors ($CARD_MAJOR vs $DRM_MAJOR)."
[ "$RENDER_MINOR" -ge 128 ] || fail "Unexpected render-node minor: $RENDER_MINOR"

if [ "$MODE" = status ]; then
    echo "GPU: $GPU_VENDOR:$GPU_DEVICE @ $PCI_SLOT"
    echo "PCI line: $PCI_LINE"
    echo "DRM card0: $DRM_MAJOR:$CARD_MINOR"
    echo "DRM renderD128: $DRM_MAJOR:$RENDER_MINOR"
    echo "Overlay: $OVERLAY"
    [ -f "$MARKER" ] && echo "Owned v2 overlay: present" || echo "Owned v2 overlay: absent"
    exit 0
fi

# Do not replace an overlay in-place: its old sysfs links must be removed
# using the saved state first. This avoids orphaned links after an update.
if [ -e "$OVERLAY" ] || [ -L "$OVERLAY" ]; then
    [ -f "$MARKER" ] || fail "$OVERLAY already exists without our ownership marker; refusing to overwrite it."
    [ "$(cat "$MARKER")" = "mocktail-drm-overlay-v2" ] || fail "Existing overlay marker does not match."
    fail "An owned overlay already exists. Run '$0 teardown' first, then apply again."
fi

PCI_DEV="$OVERLAY/devices/$PCI_SLOT"
DRM_DIR="$PCI_DEV/drm"
mkdir -p "$DRM_DIR/card0" "$DRM_DIR/renderD$RENDER_MINOR"
printf '%s\n' mocktail-drm-overlay-v2 > "$MARKER"
printf 'PCI_SLOT=%s\nDRM_MAJOR=%s\nCARD_MINOR=%s\nRENDER_MINOR=%s\n' \
    "$PCI_SLOT" "$DRM_MAJOR" "$CARD_MINOR" "$RENDER_MINOR" > "$STATE"

# Helpers: preserve real entries; replace only our known prior overlay links.
ensure_dir() {
    if [ -L "$1" ]; then fail "Expected directory but found symlink: $1"; fi
    mkdir -p "$1"
}
link_guest() { # guest target, host-visible symlink path
    target=$1 path=$2
    if [ -L "$path" ]; then
        current=$(readlink "$path")
        [ "$current" = "$target" ] && return 0
        case "$current" in
            /sys/.mocktail-drm/*|/sys/.mocktail-drm-v2/*) rm -f "$path" ;;
            *) fail "Refusing to replace unrelated symlink $path -> $current" ;;
        esac
    elif [ -e "$path" ]; then
        fail "Refusing to replace existing non-symlink sysfs entry: $path"
    fi
    mkdir -p "${path%/*}"
    ln -s "$target" "$path"
}

# PCI device attributes from the actual pciconf listing.
PCI_CLASS=$(printf '%06x' "$((0x$CLASS))")
SUBV_PAD=$(printf '%04s' "$SUBV" | tr ' ' 0)
SUBD_PAD=$(printf '%04s' "$SUBD" | tr ' ' 0)
{
    echo "0x8086" > "$PCI_DEV/vendor"
    echo "0x46b3" > "$PCI_DEV/device"
    echo "0x$SUBV_PAD" > "$PCI_DEV/subsystem_vendor"
    echo "0x$SUBD_PAD" > "$PCI_DEV/subsystem_device"
    echo "0x$REV" > "$PCI_DEV/revision"
    echo "0x$PCI_CLASS" > "$PCI_DEV/class"
    printf 'DRIVER=%s\nPCI_CLASS=%s\nPCI_ID=8086:46B3\nPCI_SUBSYS_ID=%s:%s\nPCI_SLOT_NAME=%s\n' \
        "$DRIVER_NAME" "$PCI_CLASS" "$SUBV_PAD" "$SUBD_PAD" "$PCI_SLOT" > "$PCI_DEV/uevent"
}

# Read the real 256-byte PCI configuration header. pciconf -r reads a
# 32-bit value by default; serialize each dword in little-endian byte order.
b8() {
    byte=$(( $1 & 255 ))
    printf "\\$(printf '%03o' "$byte")"
}
write_pci_config() {
    {
        offset=0
        while [ "$offset" -le 252 ]; do
            value=$(pciconf -r "$PCI_SELECTOR" "$offset" 2>/dev/null) \
                || fail "Cannot read PCI config dword at offset $offset."
            value=${value#0x}
            value=${value#0X}
            case "$value" in
                ''|*[!0123456789abcdefABCDEF]*) fail "Unexpected pciconf value at offset $offset: $value" ;;
            esac
            [ "${#value}" -le 8 ] || fail "Oversized PCI config value at offset $offset: $value"
            number=$((0x$value))
            b8 "$number"
            b8 "$((number >> 8))"
            b8 "$((number >> 16))"
            b8 "$((number >> 24))"
            offset=$((offset + 4))
        done
    } > "$PCI_DEV/config"
    chmod 444 "$PCI_DEV/config"
}
write_pci_config
[ "$(wc -c < "$PCI_DEV/config" | tr -d ' ')" = 256 ] || fail "Generated PCI config is not 256 bytes."

# PCI and DRM relationship links.
get_sys_devices_host_path
ensure_dir "$SYS_DEVICES"
ensure_dir "$SYS_DEVICES/pci0000:00"
ensure_dir "$SYS/bus"
ensure_dir "$SYS/bus/pci"
ensure_dir "$SYS/bus/pci/devices"
ensure_dir "$SYS/bus/pci/drivers"
ensure_dir "$SYS/bus/pci/drivers/$DRIVER_NAME"
ensure_dir "$SYS/class"
ensure_dir "$SYS/class/drm"
ensure_dir "$SYS/dev"
ensure_dir "$SYS/dev/char"

link_guest "$OVL_GUEST/devices/$PCI_SLOT" "$SYS_DEVICES/pci0000:00/$PCI_SLOT"
link_guest "/sys/devices/pci0000:00/$PCI_SLOT" "$SYS/bus/pci/devices/$PCI_SLOT"
link_guest "/sys/devices/pci0000:00/$PCI_SLOT" "$SYS/bus/pci/drivers/$DRIVER_NAME/$PCI_SLOT"
link_guest "/sys/bus/pci" "$PCI_DEV/subsystem"
link_guest "/sys/bus/pci/drivers/$DRIVER_NAME" "$PCI_DEV/driver"

for pair in "card0:$CARD_MINOR" "renderD$RENDER_MINOR:$RENDER_MINOR"; do
    name=${pair%%:*}
    minor=${pair#*:}
    node="$DRM_DIR/$name"
    mkdir -p "$node"
    printf '%s:%s\n' "$DRM_MAJOR" "$minor" > "$node/dev"
    printf 'MAJOR=%s\nMINOR=%s\nDEVNAME=dri/%s\nDEVTYPE=drm_minor\n' \
        "$DRM_MAJOR" "$minor" "$name" > "$node/uevent"
    link_guest "/sys/devices/pci0000:00/$PCI_SLOT" "$node/device"
    link_guest "/sys/class/drm" "$node/subsystem"
    link_guest "/sys/devices/pci0000:00/$PCI_SLOT/drm/$name" "$SYS/class/drm/$name"
    link_guest "/sys/devices/pci0000:00/$PCI_SLOT/drm/$name" "$SYS/dev/char/$DRM_MAJOR:$minor"
done

# Compatibility driver alias only; this does not mean Linux i915 is loaded.
DRIVER_UEVENT_CREATED=0
DRIVER_UEVENT="$SYS/bus/pci/drivers/$DRIVER_NAME/uevent"
if [ -L "$DRIVER_UEVENT" ]; then
    fail "Refusing to write through symlink: $DRIVER_UEVENT"
elif [ ! -e "$DRIVER_UEVENT" ]; then
    printf 'DRIVER=%s\n' "$DRIVER_NAME" > "$DRIVER_UEVENT"
    DRIVER_UEVENT_CREATED=1
fi
printf 'DRIVER_UEVENT_CREATED=%s\n' "$DRIVER_UEVENT_CREATED" >> "$STATE"

# Final verification: actual device nodes and every sysfs path must resolve.
info "GPU 8086:46b3 @ $PCI_SLOT"
info "DRM card0=$DRM_MAJOR:$CARD_MINOR renderD128=$DRM_MAJOR:$RENDER_MINOR"
for path in \
    "$SYS/class/drm/card0/dev" \
    "$SYS/class/drm/renderD$RENDER_MINOR/dev" \
    "$SYS/dev/char/$DRM_MAJOR:$CARD_MINOR/uevent" \
    "$SYS/dev/char/$DRM_MAJOR:$RENDER_MINOR/uevent" \
    "$SYS/dev/char/$DRM_MAJOR:$RENDER_MINOR/device/uevent" \
    "$SYS/bus/pci/devices/$PCI_SLOT/vendor" \
    "$SYS/bus/pci/devices/$PCI_SLOT/device" \
    "$SYS/bus/pci/devices/$PCI_SLOT/config" \
    "$SYS/bus/pci/devices/$PCI_SLOT/driver"; do
    [ -e "$path" ] || fail "Verification failed: $path"
    info "OK ${path#"$MROOT"}"
done

info "Overlay applied. It exposes sysfs metadata only; it does not emulate DRM ioctls."
info "To remove it safely: sh $0 teardown"
