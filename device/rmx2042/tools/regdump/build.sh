#!/bin/bash
# Build regdump, a static freestanding arm64 Linux binary (no NDK needed).
#   regdump DEV PHYS LEN OUT    mmap DEV at offset PHYS (read only) and copy LEN bytes to OUT
# On this phone /dev/camera-isp maps physical addresses at their own offset, so it reads the
# camera's SENINF/CAMSV/MIPI registers live while Android's camera app is streaming:
#   adb push regdump /data/local/tmp/ && adb shell "su -c '/data/local/tmp/regdump /dev/camera-isp 0x1a040000 0x8000 /data/local/tmp/r1_1a040000.bin'"
set -e
cd "$(dirname "$0")"
clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -static -fuse-ld=lld -O2 regdump.c -o regdump
ls -l regdump
