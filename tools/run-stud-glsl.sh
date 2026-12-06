#!/bin/sh
# Select the shader compatibility mode for this native Stud process tree.
set -eu
stud=${STUD_UI:-/home/gamer/Stud/build-freebsd/ui/stud-ui}
[ -x "$stud" ] || { echo "Cannot execute $stud" >&2; exit 1; }
if [ "${1:-}" = --installed-mesa ]; then
    shift
    cache=${XDG_CACHE_HOME:-"$HOME/.cache"}/stud-mesa-glsl150
    mkdir -p "$cache"
    exec env LD_LIBMAP_DISABLE=1 allow_glsl_150_uint_literals=true MESA_SHADER_CACHE_DIR="$cache" "$stud" "$@"
fi
if [ "${1:-}" = --patched-mesa ]; then
    [ "$#" -ge 2 ] || { echo "Missing staged Mesa build directory" >&2; exit 1; }
    build=$2
    shift 2
    tools=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
    cache=${XDG_CACHE_HOME:-"$HOME/.cache"}/stud-mesa-glsl150
    mkdir -p "$cache"
    exec sh "$tools/run-adl-mesa.sh" "$build" env allow_glsl_150_uint_literals=true \
        MESA_SHADER_CACHE_DIR="$cache" "$stud" "$@"
fi
cache=${XDG_CACHE_HOME:-"$HOME/.cache"}/stud-mesa-glsl400
mkdir -p "$cache"
exec env force_glsl_version=400 MESA_SHADER_CACHE_DIR="$cache" "$stud" "$@"
