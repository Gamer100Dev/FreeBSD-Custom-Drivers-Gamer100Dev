#!/bin/sh
set -u
uname -srmp
freebsd-version -kru
kldstat -v |grep -E 'i915kms|drm.ko|ttm.ko|dmabuf.ko|hwpstate'
pciconf -lv |grep -E 'vgapci|network|display'
pkg info |grep -E '^(plasma6-powerdevil|qt6-base-|kf6-kirigami-|polkit-|dbus-)'
sysctl kern.bootfile hw.model hw.ncpu hw.acpi.acline hw.acpi.battery.life machdep.hwpstate_pkg_ctrl hw.dri.i915_custom_build 2>/dev/null
sysctl -aN -W | grep -E '^dev.hwpstate_intel.[0-9]+.epp|^sys.class.drm.card[0-9]+.gt.gt[0-9]+.rps_(min|max|boost)_freq_mhz'
ifconfig -l
netstat -rn -f inet |awk '$1=="default" {print "default interface", $4}'
pgrep -l 'powerd|powerdxx|dhclient|wpa_supplicant|NetworkManager' || :
