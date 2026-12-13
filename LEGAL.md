# Legal

This is an independent, non-commercial research project. It is not affiliated with, endorsed by
or connected to Apple Inc., MediaTek Inc., Realme (realme Chongqing Mobile Telecommunications) or
Transsion Holdings. iOS, iPhone and Metal are trademarks of Apple Inc.; MediaTek and Helio are
trademarks of MediaTek Inc.; realme is a trademark of its owner. They are named only to describe
what this works with.

## Not in this repository

- **Nothing of Apple's.** No iOS binaries, disk images, dyld caches or libraries. The iOS userland
  is assembled on your machine from the IPSW that `third_party/hakios/ios165/fetch.sh` downloads
  from Apple's public update servers. XNU is open source under the APSL and is fetched from
  [apple-oss-distributions/xnu](https://github.com/apple-oss-distributions/xnu).
- **No vendor firmware.** Touch, Wi-Fi/Bluetooth and camera data are taken from your own phone by
  `device/rmx2042/pull-firmware.sh` and `tools/regdump/cam-regdump.sh` into git-ignored files.
- **No personal or device data.** No partition dumps, IMEI, serial numbers, keys or activation
  data. The serial number iOS sees is a placeholder (`HAKIOS0000000000`). Nothing here talks to
  Apple's account or activation services.

The screenshots in `screenshots/` are photos of the author's own phone running the port.

`device/rmx2042/xnuloader/identity.h` (model name, screen class and similar properties of the
iPhone X, copied from upstream HakiOS) and `device/rmx2042/mtkloader/font8x16.h` (a bitmap font
for the loader's debug text) are carried over unchanged from upstream.

## Risk

Unlocking the bootloader wipes the phone and may void its warranty. Repartitioning and flashing
can make it unbootable. Everything is done at your own risk; see
[docs/06-troubleshooting.md](docs/06-troubleshooting.md) for recovery.

If you believe a file here infringes your rights, open an issue and it will be removed.
