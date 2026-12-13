#!/bin/bash
# Write userland/system.apfs into the phone's xnusys partition, straight from the host (no
# temporary copy on the phone): that partition is where mtkloader reads XNU's root from.
# Needs Android up with root for the shell. LK's fastboot cannot take a file this large.
set -e
S=${HAKIOS_SERIAL:?set HAKIOS_SERIAL to the serial of your phone, as adb devices shows it}
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
IMG="${1:-$ROOT/../../third_party/hakios/userland/system.apfs}"
[ -f "$IMG" ] || { echo "no such image: $IMG"; exit 1; }
adb -s $S shell 'su -c "ls -l /dev/block/by-name/xnusys"' || {
	echo "xnusys not there: reboot once so the kernel rereads the partition table"; exit 1; }
# Through a file on /data: piping into dd over "adb exec-in su -c" silently drops most of it.
TMP=/data/local/tmp/system.packfs
echo "sending $(du -h "$IMG" | cut -f1) to the phone..."
adb -s $S push "$IMG" $TMP
echo "writing it to xnusys..."
adb -s $S shell "su -c 'dd if=$TMP of=/dev/block/by-name/xnusys bs=4M'"
# (the temporary copy is removed after the check below)
adb -s $S shell 'su -c "sync; dd if=/dev/block/by-name/xnusys bs=512 count=1 2>/dev/null | dd bs=1 skip=32 count=4 2>/dev/null"'
echo " <- an APFS container begins with NXSB at offset 32"
# The dd above can fail without set -e seeing it (adb shell drops its exit status when the link
# hiccups: 2026-12-13 it left xnusys half written and reported nothing). Compare the whole image.
N=$(stat -f %z "$IMG" 2>/dev/null || stat -c %s "$IMG")
echo "checking: sha256 of the first $N bytes of xnusys against the image..."
WANT=$(shasum -a 256 "$IMG" | cut -c1-64)
GOT=$(adb -s $S shell "su -c 'head -c $N /dev/block/by-name/xnusys | sha256sum'" | cut -c1-64)
if [ "$WANT" = "$GOT" ]; then echo "xnusys matches the image ($WANT)"; else
	echo "MISMATCH: xnusys $GOT, image $WANT -- write it again before booting XNU"; exit 1; fi
adb -s $S shell "rm -f $TMP"
