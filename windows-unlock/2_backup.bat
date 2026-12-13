@echo off
REM Back up the partitions you need to recover the phone. Read only.
REM Start this FIRST, then put the phone into BROM while it waits.
setlocal
cd /d "%~dp0"

net session >nul 2>nul
if errorlevel 1 (
  echo [ERROR] Run this as Administrator ^(right click -^> Run as administrator^).
  pause
  exit /b 1
)

if not exist backup mkdir backup

echo.
echo 1. Phone fully off, cable unplugged.
echo 2. Let the command wait for the device.
echo 3. Hold BOTH volume keys and plug the cable in, keep holding 10-15 s.
echo.
echo === Waiting for BROM to read partitions... ===
cd mtkclient
set PARTS=boot,lk,recovery,vbmeta,vbmeta_system,vbmeta_vendor,dtbo,para,seccfg,nvram,nvdata,protect1,protect2,persist,proinfo
set OUT=..\backup\boot.img,..\backup\lk.img,..\backup\recovery.img,..\backup\vbmeta.img,..\backup\vbmeta_system.img,..\backup\vbmeta_vendor.img,..\backup\dtbo.img,..\backup\para.img,..\backup\seccfg.img,..\backup\nvram.img,..\backup\nvdata.img,..\backup\protect1.img,..\backup\protect2.img,..\backup\persist.img,..\backup\proinfo.img

python mtk.py r %PARTS% %OUT%

echo.
dir "%~dp0backup"
echo.
echo Keep the backup folder somewhere safe. nvram/nvdata/protect* hold your IMEI and
echo calibration and are unique to your phone. Never share them.
echo Next: 3_unlock.bat ^(wipes the phone^)
pause
