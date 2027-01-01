#!/bin/sh
set -eu
cd "$(dirname "$0")/../packages"
case "${1:-}" in fbsdprofiles|aquanet) ;; *) echo 'Choose fbsdprofiles or aquanet';exit 2;;esac
version=0.1.1
[ "$1" != aquanet ] || version=0.3.0
pkg add "$1-$version.pkg"
