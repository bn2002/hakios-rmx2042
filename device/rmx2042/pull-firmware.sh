#!/bin/bash
# Collect the firmware the loader and kernel need, from YOUR phone. Nothing here is redistributed:
# the files land in fw-*/ and mtkloader/nvtfw.h, which git ignores.
#
#   pull-firmware.sh [android-boot.img]
#
#   fw-connsys/                 CONNSYS (MT6631) firmware for Wi-Fi and Bluetooth, from /vendor/firmware
#   fw-touch/nt36525b_fw.bin    the Novatek NT36525B touch firmware. The chip has no flash, and Android
#                               does not keep it in a file: it is an array inside the kernel of your
#                               stock boot image, found by tools/extract-touch-fw.py
#   mtkloader/nvtfw.h           the same firmware as C, for the loader to upload (tools/mknvtfw.py)
#
# /vendor/firmware is unreadable for the adb shell user (SELinux), so this needs Magisk root.
# Read only: nothing on the phone changes.
set -e
S=${HAKIOS_SERIAL:?set HAKIOS_SERIAL to the serial of your phone, as adb devices shows it}
HERE="$(cd "$(dirname "$0")" && pwd)"
PROJ="$(cd "$HERE/../.." && pwd)"
BOOT=${1:-$PROJ/backup/partitions/boot.img}
TMP=/data/local/tmp/hakios-fw
CONNSYS="soc1_0_patch_mcu_1a_1_hdr.bin soc1_0_ram_mcu_1a_1_hdr.bin soc1_0_ram_wifi_1a_1_hdr.bin
	soc1_0_ram_bt_1a_1_hdr.bin WIFI_RAM_CODE_soc1_0_1a_1.bin WMT_SOC.cfg BT_FW.cfg"

echo "== CONNSYS firmware"
adb -s "$S" shell "su -c 'rm -rf $TMP; mkdir -p $TMP; \
	for f in $(echo $CONNSYS); do cp /vendor/firmware/\$f $TMP/ 2>/dev/null; done; chmod 644 $TMP/*'"
mkdir -p "$HERE/fw-connsys"
for f in $CONNSYS; do adb -s "$S" pull "$TMP/$f" "$HERE/fw-connsys/" >/dev/null || echo "  missing on phone: $f"; done
adb -s "$S" shell "su -c 'rm -rf $TMP'"
ls -l "$HERE/fw-connsys"

echo "== touch firmware from $BOOT"
[ -f "$BOOT" ] || { echo "no stock boot image at $BOOT (see docs/02-backup-and-root.md)"; exit 1; }
python3 "$HERE/tools/extract-touch-fw.py" "$BOOT"
python3 "$HERE/tools/mknvtfw.py" "$HERE/fw-touch/nt36525b_fw.bin" "$HERE/mtkloader/nvtfw.h"
ls -l "$HERE/fw-touch" "$HERE/mtkloader/nvtfw.h"
