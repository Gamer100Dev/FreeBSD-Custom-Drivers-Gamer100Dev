#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
for name in fbsdprofiles aquanet;do
 version=0.1.1
 [ "$name" != aquanet ] || version=0.3.0
 archive="packages/$name-$version.pkg"
 pkg info -F "$archive" -l >/dev/null
 root=$(cat "out/$name/stage.path")
 while read -r f;do
 file=$root/usr/local/$f
 test "$(tar xOf "$archive" "/usr/local/$f"|sha256 -q)" = "$(sha256 -q "$file")" || { echo "Mismatch $f";exit 1; }
 case "$f" in
 bin/*|libexec/*|*.so)
 if ldd "$file" | grep 'not found';then exit 1;fi;;
 esac
 done <"out/$name/plist"
 echo "Verified $archive"
done
desktop-file-validate aquanet/org.freebsd.aquanet.desktop
xmllint --noout packaging/*.policy packaging/*.conf aquanet/assets/*.svg
