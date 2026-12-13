#!/bin/bash
# READ-ONLY: collect what we need to know about the phone. Writes nothing to it, skips serial/IMEI.
n=$(adb devices | awk 'NR>1 && $2=="device"' | wc -l | tr -d ' ')
[ "$n" = 1 ] || { adb devices; echo "Can dung 1 may da bam 'Cho phep go loi USB' (dang thay: $n)"; exit 1; }
out="$(cd "$(dirname "$0")" && pwd)/../logs/phone-info.txt"
{
for p in ro.product.model ro.product.device ro.product.brand ro.board.platform ro.hardware ro.soc.model ro.build.version.release \
  ro.build.version.security_patch ro.build.display.id ro.build.version.ota ro.boot.slot_suffix ro.build.ab_update \
  ro.boot.dynamic_partitions ro.boot.flash.locked ro.boot.verifiedbootstate ro.boot.vbmeta.device_state \
  sys.oem_unlock_allowed ro.oem_unlock_supported ro.treble.enabled ro.crypto.type; do
  printf '%-36s %s\n' "$p" "$(adb shell getprop $p </dev/null | tr -d '\r')"; done
echo "--- kernel"; adb shell uname -r
echo "--- cpu"; adb shell "grep -E 'Hardware|CPU part' /proc/cpuinfo"
echo "--- mem"; adb shell "grep MemTotal /proc/meminfo"
echo "--- screen"; adb shell wm size; adb shell wm density
echo "--- storage"; adb shell df -h /data
echo "--- partitions"; adb shell "ls /dev/block/by-name 2>&1" | tr '\n' ' '; echo
} 2>&1 | tee "$out"
echo "Luu tai: $out"
