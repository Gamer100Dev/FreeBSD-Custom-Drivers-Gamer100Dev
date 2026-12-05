#!/bin/sh
# Program one genuine Sixaxis/DualShock 3 over USB and verify the host address.
set -eu
fail() { echo "$*" >&2; exit 1; }
[ "$#" -eq 2 ] || fail "Usage: $0 ugenBUS.ADDR ubtNhci"
pad=${1#/dev/}
node=$2
printf '%s\n' "$pad" | grep -Eq '^ugen[0-9]+\.[0-9]+$' || fail "Invalid USB device: $1"
printf '%s\n' "$node" | grep -Eq '^ubt[0-9]+hci$' || fail "Invalid Bluetooth node: $2"
desc=$(usbconfig -d "$pad" dump_device_desc) || fail "Cannot read $pad"
id=$(printf '%s\n' "$desc" | awk '$1=="idVendor"{v=tolower($3)} $1=="idProduct"{p=tolower($3)} END{print v ":" p}')
[ "$id" = 0x054c:0x0268 ] || fail "$pad is $id, expected Sony 054c:0268"
hostinfo=$(hccontrol -n "$node" read_bd_addr) || fail "Cannot read $node"
bdaddr=$(printf '%s\n' "$hostinfo" | awk '$1=="BD_ADDR:"{print tolower($2)}')
printf '%s\n' "$bdaddr" | grep -Eq '^([0-9a-f]{2}:){5}[0-9a-f]{2}$' || fail "No Bluetooth address on $node"
[ "$bdaddr" != 00:00:00:00:00:00 ] || fail "$node has no assigned Bluetooth address"
payload=$(printf '%s\n' "$bdaddr" | awk -F: '{printf "0x01 0x00"; for(i=1;i<=6;i++) printf " 0x%s", $i}')
read_host() {
    reply=$(usbconfig -d "$pad" do_request 0xa1 1 0x03f5 0 8) || return 1
    printf '%s\n' "$reply" | sed -n 's/^REQUEST = <\([^>]*\)>.*/\1/p' | tr '[:upper:]' '[:lower:]'
}
stored=$(read_host) || fail "Cannot read the controller pairing report"
printf '%s\n' "$stored" | grep -Eq '^0x[0-9a-f]{2}( 0x[0-9a-f]{2}){7}$' || fail "Invalid controller pairing report"
if [ "$stored" != "$payload" ]; then
    # Field splitting is intentional: usbconfig takes eight separate bytes.
    reply=$(usbconfig -d "$pad" do_request 0x21 9 0x03f5 0 8 $payload) || fail "Pairing write failed"
    printf '%s\n' "$reply" | grep -q '^REQUEST = <OK>$' || fail "Controller rejected pairing request"
    stored=$(read_host) || fail "Pairing readback failed"
    [ "$stored" = "$payload" ] || fail "Controller readback did not match $bdaddr"
fi
echo "$pad has verified host address $bdaddr ($node). With btsixad running, unplug USB and press PS."
