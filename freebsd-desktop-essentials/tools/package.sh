#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p packages
for name in "$@";do case "$name" in aquanet|fbsdprofiles) ;; *) exit 2;; esac; done
if [ "$#" = 0 ];then set -- fbsdprofiles aquanet;fi
for name do
 version=0.1.1
 [ "$name" != aquanet ] || version=0.3.0
 tools/build.sh "$name"
 b=out/$name
 root=$(cat "$b/stage.path")
 deps='qt6-base polkit dbus'
 origin=sysutils
 if [ "$name" = aquanet ];then
 deps="$deps qt6-declarative qt6-svg kf6-kirigami kf6-knotifications kf6-kwallet plasma6-libplasma"
 origin=net
 fi
 (cd "$root/usr/local" && find . -type f | sed 's|^\./||' | sort) >"$b/plist"
 {
 echo "name: $name"
 echo "origin: $origin/$name"
 echo "version: \"$version\""
 echo 'prefix: /usr/local'
 echo 'maintainer: root@localhost'
 echo 'www: "https://github.com/Gamer100Dev/FreeBSD-Custom-Drivers-Gamer100Dev"'
 echo "comment: FreeBSD Desktop Essentials - $name"
 echo "desc: Native desktop service for FreeBSD. See README before enabling."
 echo 'licenselogic: single'
 echo 'licenses: [BSD2CLAUSE]'
 echo 'deps: {'
 for dep in $deps;do
 pkg query '"%n": {origin: "%o", version: "%v"},' "$dep"
 done
 echo '}'
 } >"$b/manifest"
 { echo '@owner root'; echo '@group wheel'; cat "$b/plist"; } >"$b/pkg-plist"
 pkg create -M "$b/manifest" -r "$root" -p "$b/pkg-plist" -o packages
 pkg info -F "packages/$name-$version.pkg" -l
done
(cd packages && sha256 *.pkg > SHA256)
