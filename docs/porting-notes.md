# Porting notes

What was learned bringing up each block on the RMX2042. Useful if you continue this port, or
start one for another MT6768/MT6769 phone. The general method is upstream's
[mtk-porting.md](../third_party/hakios/docs/mtk-porting.md); this page is only what differed here.

Rule of thumb used throughout: every block sits behind its own boot-arg and stays off until a run
proves it works. Read the value from Android or the vendor kernel instead of guessing, keep runs
short (2–10 min), and never raise CPU/GPU voltages above the stock OPP table.

## Boot

- **A-only, partition `boot`.** The reference Infinix is A/B (`boot_a`). All tools were changed
  to write `boot`.
- **No RAM boot.** fastbootd refuses `fastboot boot`; LK's own fastboot is not reachable
  (`reboot bootloader` boots Android). Every test is a flash of `boot`.
- **AVB footer.** LK reads the `AVBf` footer from the last 64 bytes of the 32 MiB partition.
  A shorter image leaves the previous footer in place; its `vbmeta_offset` then lands in the
  middle of the new kernel, LK parses garbage and falls to Realme UI Recovery. That was the cause
  of both early bootloops, not XNU. `tools/chainboot.py:avb_wrap()` pads to 32 MiB and writes the
  source image's vbmeta at the right offset with a new footer. The hash mismatch is ignored on an
  unlocked bootloader.
- **UART is gated.** The phone boots with `disable_uart=1`; writing to the UART aborts and loops
  in `loader_fault`. Build with `LOADER_UART=0`.
- **ramoops.** Console zone at `0x4d09f000`, pmsg at `0x4d0e0000`, `ftrace_size=4096`, zone order
  dmesg, console, ftrace, pmsg. Android's printk fills 256 KB of console in ~25 s, so the packer
  adds `loglevel=0` to Android's cmdline.
- **RAM is 4 GB**, not 6 like the reference: `XNU_MEM_SIZE=0x7f000000`, DRAM ends `0x13fff5fff`.
- **Memory map used:** XNU from `0xc0000000`; loader scratch at `0x50000000`, `0x80000000`,
  `0x80100000`; camera frame buffer at `0x60000000` (`0x3300000` bytes); audio DL1 ring at
  `0x63800000`.

## Display

LK already initialises the NT36525B panel in video mode, so no panel init is needed. The loader
finds the framebuffer from the OVL0 layer that is actually scanning out (`display_find()`), turns
off per-pixel alpha (the kernel console writes alpha 0) and the other LK layers. iOS's default
MiniIOMobileFramebuffer geometry is 1125×2436; `fbscale=2 fbfit=3` renders 750×1624 and fits it to
720×1600.

## Touch

- The panel and touch are one chip, Novatek NT36525B (TDDI). `/vendor/firmware` has a Goodix
  GT1151 file, which belongs to another variant of the phone; ignore it.
- SPI2 at `0x11012000`, mode 0, 9.6 MHz, IRQ on GPIO1, reset on GPIO23, 10 fingers.
- The chip has no flash (`tp_noflash`) and loses its firmware at every reset. Android uploads
  116 KB from an array compiled into the kernel, so `tools/extract-touch-fw.py` searches the
  decompressed kernel of the stock `boot.img` for it (header end at 0, version pair at `0x1A000`
  that sums to `0xFF`). The loader uploads it (`mtkloader/nvt.h`) and the kernel only reads
  reports (`redwood_nvt.c`).
- Healthy log: `touch: Novatek NT36525B, firmware 0x4/0xfb, reset state 0xa3, pid 0x5f2f`. A reset
  state in `0xA0..0xAF` means the chip runs the firmware.
- The IRQ pin needs its input enable set; without it the interrupt line reads low forever.
  Forcing reads without the interrupt (`touch_force`) desynchronises the chip (`0x77` fill).

## CPU and GPU

- `cpus=4` is required. With one core SpringBoard blocks in `BKSDisplayGetMainScreenInfo`
  waiting for backboardd and the screen stays on the Apple logo.
- `max_cpumon_percentage=100`, or the CPU monitor throttles `lsd` and launch services stall.
- `mtk_cpufreq=4` sets both clusters to the same OPPs Android uses.
- Mali-G52 r1p0 (`GPU_ID 0x74021000`, 3 shader cores) comes up with `mali=1` ("step 6 of 6").
  Smooth UI needs the userland built with `GL=1` and Mesa's panfrost (`DRIVERS=softpipe,panfrost`).

## Battery and RTC

This phone's fuel gauge is GM3.0, not the MT6358's FGADC path the reference uses. A voltage-based
estimate (`mtkbatt=3`) was used first; `mtkbatt=1` with `cell_uah=5000000` (5000 mAh) now matches
Android's percentage. `mtkrtc=1` reads date and time from the MT6358 RTC.

## Wi-Fi

The MT6631 firmware is the same as the Infinix's, so the reference gen4m driver works with
`connsys_step=17 connsys_wake=1`: scan, WPA2 join from Settings, Safari.

Signal bars, from disassembling SpringBoard and wifid of iOS 16.5:

- `-[SBWiFiManager _updateSignalStrength]` reads `ScaledRSSI` of the current network;
  bars = `clamp(ceil(3 × scaled), 1, 3)`.
- wifid computes `scaled = x / (2·√(x² + 450)) + 0.5` with `x = RSSI + 77.5`: 3 bars above
  −70 dBm, 2 above −85 dBm.
- SpringBoard only asks on link events, when wifid has not computed `scaled` yet (0, so 1 bar).
  A real iPhone sends periodic LQM events (`APPLE80211_M_WEIGHT_AVG_LQM_UPDATE` = 145,
  `RSSI_CHANGED` = 39).
- `apple80211_link_changed` layout matching IO80211.framework: RSSI at +4 (int32), SNR +8,
  noise +0xA (int16), involuntary +0x10, reason +0x14.
- Current workaround in `redwood_apple80211.c`: re-send link-up with the current RSSI 4 s after
  association, then every 20 s when the bar count would change. Proper fix: send real 145/39
  events, which means reversing their structs in IO80211.

## Audio

- Speaker path: MT6358 codec line out (LOL) into a SIA8101 amplifier, enabled on GPIO160 in
  one-wire mode 1. `rmxaudio=2` plays the codec's built-in sine generator; it is audible and
  produces no PMIC errors.
- PCM path under test (`rmxaudio=3`): AFE DL1 DMA (48 kHz, stereo, 16-bit) → ADDA DL → MTKAIF
  (GPIO136–139 function 1) → codec normal path → LOL → SIA8101. Registers from
  `mt6768-reg.h`: DL1 base/cur/end `0x40/0x44/0x48`, MSB `0xb00/0xb08`, rate `AFE_DAC_CON1[3:0]`
  (48 kHz = 10), mono bit 21, enable `AFE_DAC_CON0` bit 1, `CONN3` bit 5 (I05→O03), `CONN4` bit 6
  (I06→O04). If `DL1 cur` moves inside the ring, DMA is running.
- Next: connect `/dev/redwood-audio` (where iOS writes PCM) to the DL1 ring, then volume keys
  (the HUD needs working iOS audio first).

## Camera

- **Rear:** Samsung S5KGM1SP, ID `0x08D1` at `0x2d`, I2C2 (GPIO103/104). Analog csi2a/2b
  (`0x11c14000/0x11c15000`), SENINF port `0x4200/0x4a00`; mux0 → ISP at 4000×3000, mux3 → CAMSV_1
  (PDAF data); GRBG, black level 64. With `rmxcam=2` the 635-command init and 311-command preview
  tables go through with 0 NAKs and the frame counter runs at ~30 fps.
- **Front:** OmniVision OV16A1Q, ID `0x1641` at `0x10`, I2C4 (GPIO105/106). Analog csi1a/1b
  (`0x11c12000/0x11c13000`), SENINF port `0x2200/0x2a00`, mux0 → ISP; 2328×1748, 4 lanes, BGGR,
  black 64. Exposure `0x3501/02`, frame length `0x380e/0f`, gain `0x3508/09` (`0x100` = 1×,
  max `0xf80`).
- `SENINF+0x8`: one nibble per mux, the input port (front `0x43212`, rear `0x44214`).
- Rails: AVDD from VCAMA1 (2.8 V), DVDD from VCAMD at 1.2 V (`0x0600`), PMIC HWCID `0x5820`.
- **GPIO23 is touch reset on this phone.** The reference camera driver toggled it; it was removed.
- Status: the sensor streams (`0x0100 = 1`) but no SENINF register changes, including the port
  counters (`+0x2a1c/+0x2a30` on port 3), so the MIPI signal does not reach the receiver. Not a
  DMA problem.
- Reading the vendor's live state: no `/dev/mem`, no debugfs, but `/dev/camera-isp` can be mmapped
  at physical offsets. `tools/regdump` does that without ptrace while the stock camera streams.
- Remaining steps to a working Camera app: full frame in RAM (`tools/camthumb.py` to view it),
  `mtkcam=5` for `/dev/redwood-camera`, add the `com.apple.tccd` job to the system image
  (`MORE_JOBS=com.apple.tccd`) or Camera.app gets no permission, then repeat the receiver work for
  the rear camera on port 4/csi2.

## Why not iOS 17+

The A75/A55 cores are ARMv8.2 without pointer authentication. From iOS 17 Apple ships only
arm64e, which uses `BRAA`, `RETAA`, `LDRAA` and friends; on this CPU those are undefined
instructions. iOS 16 is the last release with plain arm64 slices (iPhone 8 and X).

## Not done

- eMMC writes (persistent settings, `/private/var`)
- Bluetooth (the reference has HCI over STP for the same MT6631, see upstream
  `bluetooth-mtk-porting.md`)
- haptics, cellular, sensors (SCP sensor hub)
