@echo off
REM Check the BROM connection. Read only: nothing is written to the phone.
REM Start this FIRST, then put the phone into BROM while it waits.
setlocal
cd /d "%~dp0"

net session >nul 2>nul
if errorlevel 1 (
  echo [ERROR] Run this as Administrator ^(right click -^> Run as administrator^).
  pause
  exit /b 1
)

echo.
echo 1. The phone must be fully off and unplugged.
echo 2. This command starts and waits for the device. Let it wait.
echo 3. Then hold BOTH volume keys, and while holding them plug the cable in.
echo    Keep holding for 10-15 s. A black screen is expected.
echo.
echo === Waiting for BROM... ===
cd mtkclient
python mtk.py --debugmode printgpt > "%~dp0logs_check.txt" 2>&1

echo.
type "%~dp0logs_check.txt" | findstr /I "CPU HW_CODE SOC_ID detected BROM Handshake preloader exploit"
echo.
echo Success looks like: CPU MT6768/MT6769 followed by the partition table.
echo Full log: logs_check.txt
pause
