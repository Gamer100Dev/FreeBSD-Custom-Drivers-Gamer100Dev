#!/bin/sh
# Build and install both FreeBSD Mesa packages, or stage them for an A/B test.
set -eu
fail() { echo "$*" >&2; exit 1; }
install=yes
case ${1:-} in --stage-only) install=no; shift ;; esac
[ "$#" -le 1 ] || fail "Usage: $0 [--stage-only] [BUILD-BASE]"
[ "$(uname -s)" = FreeBSD ] || fail "Run on FreeBSD with the ports build dependencies installed."
repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
ports=${PORTSDIR:-/usr/ports}
base=${1:-"$HOME/mesa-adl-builds"}
mkdir -p "$base"
base=$(CDPATH= cd -- "$base" && pwd)
for port in mesa-libs mesa-dri; do
    dir="$ports/graphics/$port"
    [ -f "$dir/Makefile" ] || fail "Missing $dir/Makefile"
    version=$(make -C "$dir" -V '${MESAVERSION}')
    [ "$version" = 26.2.2 ] || fail "Expected Mesa 26.2.2 in $dir, found $version"
done
options=$(make -C "$dir" -V '${PORT_OPTIONS}')
for option in iris anv; do
    case " $options " in *" $option "*) ;; *) fail "Enable $option in graphics/mesa-dri";; esac
done
src="$repo/vendor/mesa"
revision=3281a69a8bfd9f997e91c15ed0e6290cae12dd32
git -C "$repo" submodule update --init --depth 1 -- vendor/mesa
[ "$(git -C "$src" rev-parse HEAD)" = "$revision" ] || fail "Unexpected vendor/mesa revision"
patches="$repo/patches/mesa"
work=$(mktemp -d "$base/26.2.2.XXXXXXXX")
echo "Build directory: $work"
dist=${DISTDIR:-"$base/distfiles"}
mkdir -p "$dist"
dist=$(CDPATH= cd -- "$dist" && pwd)
portmake() { make -C "$dir" BATCH=yes DISTDIR="$dist" WRKDIRPREFIX="$work/work" "$@"; }

git -C "$repo" apply --numstat -p0 "$patches"/*.patch | awk '{print $3}' | sort -u > "$work/patched-files"
test -s "$work/patched-files"
for port in mesa-libs mesa-dri; do
    dir="$ports/graphics/$port"
    portmake patch
    tree=$(portmake -V '${WRKSRC}')
    # Verify the original code against the pinned git objects after port patches.
    while IFS= read -r file; do
        original=$(git -C "$src" rev-parse "$revision:$file")
        [ "$(git hash-object "$tree/$file")" = "$original" ] ||
            fail "Port patches changed $file; check the patch against this ports tree."
    done < "$work/patched-files"
    (cd "$tree" && git apply --no-index -p0 --check "$patches"/*.patch &&
        git apply --no-index -p0 "$patches"/*.patch)
    if [ "$install" = yes ]; then
        portmake PACKAGES="$work/packages" package
        archive=$(portmake -V '${WRKDIR_PKGFILE}')
        test -s "$archive"
        echo "$archive" > "$work/$port.package"
    else
        portmake stage
    fi
    stage=$(portmake -V '${STAGEDIR}${PREFIX}')
    echo "$stage" > "$work/$port.path"
done

gl=$(cat "$work/mesa-libs.path")
vk=$(cat "$work/mesa-dri.path")
test -s "$gl/lib/libgallium-26.2.2.so"
test -s "$vk/lib/libvulkan_intel.so"
# Preserve the port's manifest and API version, replacing only the library path.
python=$(portmake -V '${PYTHON_CMD}')
"$python" - "$vk" "$work/intel.json" <<'PY'
import json
from pathlib import Path
import sys
stage = Path(sys.argv[1])
(manifest,) = (stage / "share/vulkan/icd.d").glob("intel_icd*.json")
data = json.loads(manifest.read_text())
data["ICD"]["library_path"] = str(stage / "lib/libvulkan_intel.so")
Path(sys.argv[2]).write_text(json.dumps(data, indent=2) + "\n")
PY
if [ "$install" = yes ]; then
    set -- "$(cat "$work/mesa-libs.package")" "$(cat "$work/mesa-dri.package")"
    # Check the package manifests, since a stage may contain unowned files.
    pkg query -F "$1" '%Fp' | grep -q '/lib/libgallium-26\.2\.2\.so$' || fail "Missing Gallium library in $1"
    pkg query -F "$2" '%Fp' | grep -q '/lib/libvulkan_intel\.so$' || fail "Missing Intel ICD library in $2"
    pkg query -F "$2" '%Fp' | grep -q '/share/vulkan/icd.d/intel_icd.*\.json$' || fail "Missing Intel ICD manifest in $2"
    # One local solver transaction also replaces the same stock package version.
    if [ "$(id -u)" -eq 0 ]; then
        pkg install -l -N -f -y "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo pkg install -l -N -f -y "$@"
    elif command -v doas >/dev/null 2>&1; then
        doas pkg install -l -N -f -y "$@"
    else
        fail "Packages are ready in $work/packages. As root, run: pkg install -l -N -f -y \"$1\" \"$2\""
    fi
    echo "Installed patched mesa-libs and mesa-dri. Restart the graphics application."
    if pkg info -e mesa-devel; then
        echo "For Stud with the installed stable libraries: sh \"$repo/tools/run-stud-glsl.sh\" --installed-mesa"
    fi
fi
echo "Ready. Run: sh \"$repo/tools/run-adl-mesa.sh\" \"$work\" vkpeak"
