#!/bin/bash
# One build and one run on the RMX2042.
#   bash tools/build-test.sh [tag]        log goes to logs/<tag> at the top of the repository
#   bash tools/build-test.sh --args       print the default boot-args
# Builds the loader and the payload, packs them into the rooted Android boot image, flashes boot
# through fastbootd, asks for one XNU boot, and pulls the log when Android comes back.
# Only boot is ever written; the image boots Android unless tools/boot-xnu.sh asks for XNU.
set -e
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PROJ="$(cd "$ROOT/../.." && pwd)"
TAG=${1:-xnu-touch}
SECS=${XNU_SECS:-160}
KERNEL="$PROJ/third_party/hakios-lancelot/xnu-src/xnu-8796.121.2/BUILD/obj/DEVELOPMENT_ARM64_BCM2837/mach.development.bcm2837"
RAMDISK="${RAMDISK:-$PROJ/third_party/hakios/userland/root.apfs}"

# The boot-args every working run since run 23 has used (docs/05-hardware.md explains each one).
# Add feature switches on top through XNU_ARGS, e.g. XNU_ARGS="$(tools/build-test.sh --args) rmxaudio=2".
BASE_ARGS="cpus=4 fbscale=2 fbfit=3 fb_flip=1 fb_flip_base=0x7ba50000 fb_flip_size=0xfb0000 max_cpumon_percentage=100 \
touchscreen=4 buttons=3 power_exit=3 mtkbatt=1 mtkrtc=1 cell_uah=5000000 mali=1 mtk_cpufreq=4 connsys_step=17 connsys_wake=1"
[ "${1:-}" = --args ] && { echo "$BASE_ARGS"; exit 0; }
ARGS=${XNU_ARGS:-$BASE_ARGS}
S=${HAKIOS_SERIAL:?set HAKIOS_SERIAL to your phone serial (adb devices)}
CORES=$(expr "$ARGS" : '.*cpus=\([0-9]*\)' || echo 4)

for f in "$KERNEL" "$RAMDISK"; do
    [ -f "$f" ] || { echo "missing $f"; exit 1; }
done

echo "== loader =="
bash "$ROOT/mtkloader/build.sh" -DXNU_ROOT_EMMC=1 -DXNU_WDT_SECONDS=0 -DXNU_CORES="$CORES" \
    -DXNU_WATCH_SECONDS=$((SECS + 60)) "-DXNU_RETURN_AFTER=\"$SECS\"" \
    "-DXNU_EXTRA_ARGS=\"$ARGS\"" | tail -1

echo "== payload =="
python3 "$PROJ/third_party/hakios/xnuloader/mkpayload.py" -o "$ROOT/build-payload.bin" \
    kernel="$KERNEL" ramdisk="$RAMDISK"

echo "== flashed image =="
CHAINBOOT_EXTRA_CMDLINE=loglevel=0 python3 "$ROOT/mtkloader/build_flashed.py" \
    "${BOOT_IMG:-$PROJ/backup/partitions/magisk_patched.img}" | tail -2

echo "== flash =="
bash "$PROJ/scripts/flash-and-watch.sh" "$ROOT/xnu-flashed-slot_a.img" "$TAG-android"

echo "== asking for one XNU boot =="
HAKIOS_SERIAL="$S" bash "$ROOT/tools/boot-xnu.sh"
echo "XNU runs ${SECS}s; Android comes back by itself"
# adb still answers for a few seconds after `adb reboot`: wait for the phone to leave first, or the
# pstore pulled below is the Android that asked for XNU (runs 15 and 19 lost their logs that way)
for i in $(seq 1 30); do
    [ "$(adb -s "$S" get-state 2>/dev/null)" = device ] || break
    sleep 1
done
for i in $(seq 1 $(( (SECS + 300) / 3 ))); do
    [ "$(adb -s "$S" get-state 2>/dev/null)" = device ] && break
    sleep 3
done
sleep 5
bash "$PROJ/scripts/pull-pstore.sh" "$PROJ/logs/$TAG"
echo "== touch / battery / gpu lines =="
grep -hiE "nvt:|touch:|mtkbatt:|mali" "$PROJ/logs/$TAG"/console-ramoops-* 2>/dev/null | head -40 || true
