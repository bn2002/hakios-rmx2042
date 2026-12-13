# 1. Unlock the bootloader

The Realme 6i has no official unlock path that works today, so the bootloader is unlocked from
BROM, the MediaTek boot ROM, with [mtkclient](https://github.com/bkerler/mtkclient).

> [!WARNING]
> Unlocking erases all user data. Do not continue on a phone you care about.

## Why Windows

On macOS mtkclient can claim the BROM device, but the handshake times out every time, even as
root. On Windows, [UsbDk](https://github.com/daynix/UsbDk) gives libusb clean raw access and the
handshake works. You only need Windows for this step and for disaster recovery; everything else
is done on the Mac.

## What you need

- Windows 10/11 x64, with admin rights
- [Python 3.11 or 3.12](https://www.python.org/downloads/) (tick "Add Python to PATH"; not the
  Microsoft Store build)
- [Git for Windows](https://git-scm.com/download/win)
- [UsbDk](https://github.com/daynix/UsbDk/releases), the 64-bit `.msi`. Reboot after installing.
- Battery above 40%

## Steps

Copy the `windows-unlock/` folder to the PC, then run each script **as Administrator**
(right click, *Run as administrator*).

1. `setup.bat` clones mtkclient at the tested commit, installs its requirements and runs
   `patch_mtkclient.py`. The patch fixes two upstream problems on Windows: UsbDk is not enabled in
   `usblib.py`, and a fresh BROM connection never initialises the preloader in `connect()`.
2. `1_check.bat` reads the partition table. Read only.
3. `2_backup.bat` dumps `boot`, `lk`, `recovery`, `vbmeta*`, `dtbo`, `nvram`, `nvdata`,
   `protect1/2`, `persist`, `proinfo` and a few others into `backup\`.
4. `3_unlock.bat` runs `da seccfg unlock`. Type `YES` to confirm.

### Entering BROM

The BROM window is short. **Start the script first**, let it sit at "waiting for device", then:

1. Unplug the phone and hold power for ~15 s so it is fully off.
2. Hold **both** volume keys.
3. Keep holding and plug the USB cable in. Hold for another 10–15 s.
4. The screen stays black. That is expected.

You can confirm Windows sees it with `UsbDkController -n`: look for `0x0E8D 0x0003`.

After a successful unlock, boot the phone. You will see the orange-state warning, then Android
wipes itself and starts the setup wizard.

## Keep your backup

Copy `backup\` somewhere safe. `boot.img` from it is needed later (it is your stock boot image).
`nvram`, `nvdata` and `protect*` contain your IMEI and calibration data: they are unique to your
phone, so never upload or share them.

Recovery steps using this backup are in [06-troubleshooting.md](06-troubleshooting.md).
