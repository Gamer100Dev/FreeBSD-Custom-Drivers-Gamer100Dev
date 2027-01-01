#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
dest=/etc/rc.conf.d/bluetooth
bin=/usr/local/libexec/mt7902bt
if [ -e "$dest" ] && ! cmp -s etc/mt7902bt.rc "$dest"; then
    echo "Existing Bluetooth configuration left intact. Merge the hook manually." >&2
    exit 1
fi
tmp=$(mktemp -d)
trap 'rm -f "$tmp/mt7902bt"; rmdir "$tmp"' EXIT
cc -Wall -Wextra -Werror -O2 tools/mt7902bt.c -lmd -o "$tmp/mt7902bt"
sh -n etc/mt7902bt.rc
"$tmp/mt7902bt" --probe "${1:-ubt0}"
install -o root -g wheel -m 0555 "$tmp/mt7902bt" "$bin"
install -o root -g wheel -m 0644 etc/mt7902bt.rc "$dest"
