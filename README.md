# iOS 16.5 on the Realme 6i (RMX2042)

Apple's open-source XNU kernel and the iOS 16.5 userspace (launchd, SpringBoard, the stock apps)
running on a Realme 6i, a MediaTek Helio G80 (MT6768) phone.

This is a research port built on top of the [HakiOS](https://github.com/oosexgang/hakios-xnu-kernel)
project. It is not a ROM. Android stays on the phone and boots as usual: a small loader sits in
front of Android's kernel and starts XNU only when you ask for it, and the phone goes back to
Android after every run.

<p align="center">
  <img src="screenshots/homescreen.jpg" width="30%" alt="Home screen">
  <img src="screenshots/settings.jpg" width="30%" alt="Settings">
  <img src="screenshots/about.jpg" width="27%" alt="Settings, About: iOS 16.5">
</p>

## What works

- Boots to the iOS 16.5 home screen; Settings and the stock apps open
- Touch screen (multi-touch)
- GPU acceleration on the Mali-G52, smooth scrolling and animations
- Wi-Fi: scan, join WPA2 networks, browse with Safari
- Battery percentage and charging state
- Date and time from the RTC
- Power button (hold 3 s to go back to Android)
- Speaker test tone (codec and amplifier work; iOS sound does not yet)
- Android keeps working; iOS is started on demand from an app

## Status

| Component | Status | Notes |
| --- | --- | --- |
| Boot | Works | `mtkloader` chained in front of Android in the `boot` partition |
| Display | Works | 720×1600, iOS rendered at scale 2 |
| Touch | Works | Novatek NT36525B over SPI, firmware uploaded by the loader |
| GPU | Works | Mali-G52 MC2 via Mesa panfrost, smooth UI |
| CPU | Works | 4 cores, DVFS matching Android's clocks |
| Wi-Fi | Works | WPA2 join from Settings, Safari works. Signal bars not accurate yet |
| Battery | Works | Percentage from the PMIC gauge |
| RTC | Works | Correct date and time |
| Storage | Read-only | System image read from a dedicated eMMC partition; settings are not saved |
| Buttons | Partial | Power works, volume keys have no HUD yet |
| Audio | Partial | Speaker path works (test tone), no iOS audio yet |
| Camera | Partial | Both sensors probed, rear sensor streams, no frames in RAM yet |
| Bluetooth, cellular, haptics | Missing | |

### Why iOS 16.5 and not newer

The Cortex-A75/A55 cores in the MT6768 are ARMv8.2 and have no pointer authentication (PAC).
From iOS 17 on, Apple only ships arm64e binaries, which use `BRAA`/`RETAA`/`LDRAA` and fault on
this CPU. iOS 16 is the last release with plain arm64 slices (for the iPhone 8 and X).

## How it works

```
BROM -> preloader -> LK -> mtkloader ----> Android kernel (normal boot)
                              |
                              +--> XNU (only when the pmsg flag is set)
                                    -> eMMC "xnusys" partition (APFS system image, read-only)
                                    -> launchd -> backboardd -> SpringBoard
```

- `mtkloader` is packed into your own Magisk-patched boot image. On every boot it checks the
  ramoops pmsg zone for `DARWIN-REDWOOD:BOOT-XNU`. If it is not there, Android boots.
- The **Boot iOS** app (or `tools/boot-xnu.sh`) writes that flag and reboots. The loader brings
  up touch firmware, PMIC rails and clocks, builds a device tree and jumps into XNU.
- After `XNU_SECS` seconds the kernel hands its log back to the loader, which reboots into Android.
  The log is then in `/sys/fs/pstore`.
- The iOS system image (about 2.3 GB) lives in `xnusys`, a 4 GB partition carved from the end of
  `userdata`. Only `boot` and `xnusys` are ever written.

## Requirements

- A Realme 6i (RMX2042) you are willing to wipe. Other MT6768 phones need their own port.
- A Windows PC for the one-time bootloader unlock (BROM via UsbDk; this did not work on macOS).
- A Mac for building (macOS 14+, Command Line Tools). Linux should work for the kernel, see
  upstream's `xnu/README.md`, but only macOS was tested for this port.
- About 30 GB free disk space and a fast connection (iOS 16.5 is fetched from Apple's CDN).
- `adb`/`fastboot`, Python 3, `ld.lld` (Homebrew `lld`) or zig, 7-Zip (`7zz`), the iOS 16.5 SDK from
  [theos/sdks](https://github.com/theos/sdks).

## Guide

Follow these in order:

1. [Unlock the bootloader](docs/01-unlock.md) (Windows, BROM)
2. [Back up, root and fix USB](docs/02-backup-and-root.md)
3. [Build the kernel, loader and iOS images](docs/03-build.md)
4. [Install and boot iOS](docs/04-install-and-boot.md)
5. [Hardware and boot-args](docs/05-hardware.md)
6. [Troubleshooting and recovery](docs/06-troubleshooting.md)

[docs/porting-notes.md](docs/porting-notes.md) has what was learned bringing up each block, useful
if you want to continue the port or start one for another MT6768 phone.

## Repository layout

```
device/rmx2042/          everything specific to this phone
  mtkloader/             bare-metal chain loader: display, touch firmware upload, eMMC, device tree
  xnuloader/             payload packer and the iPhone identity the loader hands to iOS
  tools/                 build-test.sh (build + flash + run + logs), boot-xnu.sh, system-flash.sh,
                         gpt-carve.py, extract-touch-fw.py, camera tools, probes
  pull-firmware.sh       firmware from your own phone
third_party/hakios/          HakiOS common tree: iOS userland build, iOS 16.5 fetch, toolchain
third_party/hakios-lancelot/ HakiOS kernel tree with the RMX2042 drivers in xnu/files/bsd/dev/
android/bootios/         "Boot iOS" app: one button that starts iOS from Android
android/magisk-usb-fix/  Magisk scripts that stop Realme UI from falling back to charge-only USB
windows-unlock/          BROM backup and bootloader unlock for Windows (mtkclient + UsbDk)
scripts/                 setup, flashing and log helpers
docs/                    the guide
```

Both trees under `third_party/` are trimmed copies of upstream with this port's changes applied;
[third_party/README.md](third_party/README.md) lists the exact upstream commits and every change.
Apple's XNU sources are not included: `scripts/setup-workspace.sh` fetches them from
[apple-oss-distributions/xnu](https://github.com/apple-oss-distributions/xnu). Nothing from iOS,
the phone vendor or the author's phone is in this repository; see [LEGAL.md](LEGAL.md).

## Credits

This port would not exist without these projects:

- [oosexgang/hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel/tree/mtk) (branch `mtk`,
  commit [`a962798`](https://github.com/oosexgang/hakios-xnu-kernel/commit/a962798418fa1ebaa06554a69955803860907c6b)):
  the XNU patch set, iOS userland build, loader and tools this is built on. Vendored in `third_party/hakios`.
- [Scion-Project/hakios-mt6768](https://github.com/Scion-Project/hakios-mt6768) (fork of
  [oosexgang/hakios-mt6768](https://github.com/oosexgang/hakios-mt6768), commit
  [`e0c5d9c`](https://github.com/Scion-Project/hakios-mt6768/commit/e0c5d9ce35411cd13140d49edd781df06a973e68)):
  the Infinix Hot 20 port on the same SoC. `device/rmx2042` started as a copy of it.
- [RichkovGit/hakios-lancelot](https://github.com/RichkovGit/hakios-lancelot) (commit
  [`5adbcea`](https://github.com/RichkovGit/hakios-lancelot/commit/5adbcea4fe1354c087af81b6ae45fcb11e70466e)):
  the Redmi 9 port; its kernel tree is the one patched and built here. Vendored in `third_party/hakios-lancelot`.
- [bkerler/mtkclient](https://github.com/bkerler/mtkclient) (commit
  [`f591dcf`](https://github.com/bkerler/mtkclient/commit/f591dcffa90684ea6e6973c373dd06a8a0a5c640)):
  BROM access, backup and unlock. Cloned and patched by `windows-unlock/setup.bat`.
- [daynix/UsbDk](https://github.com/daynix/UsbDk): raw USB on Windows.
- [topjohnwu/Magisk](https://github.com/topjohnwu/Magisk): root on Android.
- [theos/sdks](https://github.com/theos/sdks): the iOS 16.5 SDK.
- [apple-oss-distributions/xnu](https://github.com/apple-oss-distributions/xnu): XNU itself.
- [Mesa](https://gitlab.freedesktop.org/mesa/mesa): panfrost for the Mali GPU.
- [realme-kernel-opensource/realmeC3-narzo10A-narzo10-6i-kernel-source](https://github.com/realme-kernel-opensource/realmeC3-narzo10A-narzo10-6i-kernel-source):
  Realme's GPL kernel source, read (not copied) for register layouts, the touch driver and camera
  sensor sequences.

## Disclaimer

This is an educational project. Unlocking the bootloader wipes the phone and may void its warranty.
You can brick your device; you do everything here at your own risk. Not affiliated with Apple,
MediaTek or Realme. See [LEGAL.md](LEGAL.md).

## License

Loader, tools and scripts: MIT ([LICENSE](LICENSE)). The XNU patch set and kernel files under
`third_party/hakios-lancelot/xnu/`: Apple Public Source License 2.0 ([LICENSE.APSL](LICENSE.APSL)),
like the XNU sources they apply to. Upstream code keeps the license stated in its own files.
