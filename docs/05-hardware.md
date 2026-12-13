# 5. Hardware and boot-args

## The phone

| | Realme 6i (RMX2042) |
| --- | --- |
| SoC | MediaTek Helio G80, MT6768 (DT says MT6769V/CU, board `oppo6769`) |
| CPU | 2× Cortex-A75 + 6× Cortex-A55 (ARMv8.2, no PAC). XNU runs on 4 cores |
| GPU | Mali-G52 MC2 |
| RAM | 4 GB (DRAM ends at `0x13fff5fff`) |
| Storage | eMMC on MSDC0 |
| Display | 720×1600 video-mode DSI, Novatek NT36525B TDDI, gate IC SM5109 |
| Touch | NT36525B (same silicon as the panel), SPI2 at `0x11012000`, IRQ GPIO1, reset GPIO23 |
| PMIC | MT6358 + MT6370 |
| Wi-Fi/BT | MT6631 via CONNSYS |
| Audio | MT6358 codec, SIA8101 speaker amp (GPIO160, one-wire mode 1) |
| Rear camera | Samsung S5KGM1SP, ID `0x08D1` at `0x2d` on I2C2 |
| Front camera | OmniVision OV16A1Q, ID `0x1641` at `0x10` on I2C4 |
| Boot | A-only, partition `boot` (32 MiB), fastbootd only |

## Default boot-args

`build-test.sh` uses these unless `XNU_ARGS` is set:

| Arg | What it does |
| --- | --- |
| `cpus=4` | Four cores. With `cpus=1` SpringBoard hangs waiting on backboardd and you only get the Apple logo |
| `fbscale=2 fbfit=3` | iOS renders at scale 2 and the frame is fitted to the 720×1600 panel |
| `fb_flip=1 fb_flip_base=0x7ba50000 fb_flip_size=0xfb0000` | double-buffered scanout in LK's framebuffer region |
| `max_cpumon_percentage=100` | stops the kernel CPU monitor from throttling `lsd`, which otherwise stalls launch services |
| `touchscreen=4` | Novatek NT36525B driver (`redwood_nvt.c`) |
| `buttons=3 power_exit=3` | keys through the PMIC; hold power 3 s to leave iOS |
| `mtkbatt=1 cell_uah=5000000` | battery percentage from the MT6358 gauge, 5000 mAh cell |
| `mtkrtc=1` | date and time from the PMIC RTC |
| `mali=1` | power up the Mali-G52 for Mesa panfrost |
| `mtk_cpufreq=4` | clock the CPU clusters to Android's OPPs. Never above stock voltages |
| `connsys_step=17 connsys_wake=1` | full Wi-Fi bring-up (firmware, gen4m driver, wake handling) |

## Experimental switches

Add these on top of the defaults. They are off by default because they are not finished.

| Arg | Status |
| --- | --- |
| `rmxaudio=2` | plays a tone from the MT6358 sine generator through the speaker. Confirmed audible |
| `rmxaudio=3 rmxaudio_start=N` | PCM playback through the AFE DL1 DMA, N seconds after boot. Under test |
| `rmxcam=2` | probes both camera sensors and streams the rear one (frame counter runs at ~30 fps) |
| `mtkcam=1 mtkcam_start=30 mtkcam_var=7` | front camera through the SENINF receiver, three variants. Needs local register tables, see below |

### Camera register tables

The camera drivers need the sensor init tables from Realme's kernel source and register dumps
from your own phone. They are vendor data, so they are generated locally and never committed:

```sh
# Realme's GPL kernel source, for the sensor init tables
git clone --depth 1 https://github.com/realme-kernel-opensource/realmeC3-narzo10A-narzo10-6i-kernel-source.git ref-kernel

# live receiver registers: open the stock camera app on the front camera, then
bash device/rmx2042/tools/regdump/cam-regdump.sh logs/camera/regs_front
# switch to the rear camera, then
bash device/rmx2042/tools/regdump/cam-regdump.sh logs/camera/regs_rear

python3 device/rmx2042/tools/camfront.py \
  ref-kernel/drivers/misc/mediatek/imgsensor/src/common/v1/monetx_ofilm_front_ov16a1q/ov16a1qmipiraw_Sensor.c \
  logs/camera/regs_front logs/camera/regs_rear \
  third_party/hakios-lancelot/xnu-src/xnu-8796.121.2/bsd/dev
```

`regdump` is a tiny static arm64 binary (`device/rmx2042/tools/regdump/`) that mmaps
`/dev/camera-isp`, which on this kernel maps physical addresses at their own offset. Android has
no `/dev/mem` and no debugfs, so this is the only way to read the registers while the vendor
stack is streaming. Without the tables the kernel still builds and the camera driver logs that
it is disabled.

## Reading the logs

After each run `build-test.sh` pulls `/sys/fs/pstore` into `logs/<tag>/`:

- `console-ramoops-*`: the loader's and kernel's console. Android's printk can wrap the zone and
  split it, so the loader lines are often in the highest-numbered record.
- `pmsg-ramoops-0`: what the kernel kept for the host (up to 64 KB), the best place for driver
  output.

To pull them by hand: `bash scripts/pull-pstore.sh logs/<name>`.
