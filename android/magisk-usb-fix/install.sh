#!/bin/bash
# Install the USB fix as Magisk boot scripts. Needs root (Magisk) on the phone.
set -e
S=${HAKIOS_SERIAL:?set HAKIOS_SERIAL to your phone serial (adb devices)}
HERE="$(cd "$(dirname "$0")" && pwd)"
adb -s "$S" push "$HERE/post-fs-data.sh" "$HERE/service.sh" /data/local/tmp/ >/dev/null
adb -s "$S" shell "su -c 'mkdir -p /data/adb/post-fs-data.d /data/adb/service.d && \
  cp /data/local/tmp/post-fs-data.sh /data/adb/post-fs-data.d/usb-charge-only-off.sh && \
  cp /data/local/tmp/service.sh /data/adb/service.d/usb-mtp.sh && \
  chmod 755 /data/adb/post-fs-data.d/usb-charge-only-off.sh /data/adb/service.d/usb-mtp.sh && \
  rm /data/local/tmp/post-fs-data.sh /data/local/tmp/service.sh'"
echo "installed; reboot, then check /data/local/tmp/usb-mtp.last on the phone"
