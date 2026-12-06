#!/bin/sh
# Use Mesa's supported GLSL 4.00 mode for this native Stud process tree.
set -eu
stud=${STUD_UI:-/home/gamer/Stud/build-freebsd/ui/stud-ui}
[ -x "$stud" ] || { echo "Cannot execute $stud" >&2; exit 1; }
cache=${XDG_CACHE_HOME:-"$HOME/.cache"}/stud-mesa-glsl400
mkdir -p "$cache"
exec env force_glsl_version=400 MESA_SHADER_CACHE_DIR="$cache" "$stud" "$@"
