#!/bin/sh
# Read-only. Optionally supply one presented interval in milliseconds per line.
set -eu
secs=${1:-30}
case $secs in *[!0-9]*|'') exit 2;; esac
umask 077
dir=$(mktemp -d "${TMPDIR:-/tmp}/essentials.XXXXXX")
echo "$dir"
sample(){
 date +%s
 fbsd-powerctl get 2>/dev/null || echo 'profile unavailable'
 sysctl hw.acpi.acline hw.acpi.battery.rate hw.acpi.battery.life 2>/dev/null || :
 sysctl dev.cpu dev.hwpstate_intel 2>/dev/null |grep -E '\.(temperature|freq|epp):' || :
 ps -axo comm,pcpu,rss |awk '$1~/^(aquanetd|aquanet|fbsdprofiles|powerd|kwin_wayland)$/'
 if [ "${GPU_TELEMETRY:-0}" = 1 ];then sysctl -n hw.dri.i915_power || :;fi
}
sample >"$dir/before"
sleep "$secs"
sample >"$dir/after"
if [ "$#" -gt 1 ];then
 awk '/^[0-9]+([.][0-9]+)?$/&&$1>0 {print $1}' "$2" |sort -rn >"$dir/frames"
 awk '{sum+=$1;t[NR]=sum} END{if(NR){print "intervals",NR,"FPS",1000*NR/sum;for(i=100;i<=1000;i*=10){k=int(NR/i);if(k) print 100/i "% low",1000*k/t[k]}}}' "$dir/frames" |tee "$dir/stats"
fi
