#!/bin/sh
# Stage the two ports which own the native Iris and ANV libraries.
set -eu
fail() { echo "$*" >&2; exit 1; }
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
    portmake stage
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
echo "Ready. Run: sh \"$repo/tools/run-adl-mesa.sh\" \"$work\" vkpeak"
