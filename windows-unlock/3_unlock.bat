@echo off
REM Unlock the bootloader. THIS WIPES ALL USER DATA.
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
echo ************************************************************
echo *  This unlocks the bootloader and ERASES all user data.   *
echo *  It cannot be undone. Run 2_backup.bat first.            *
echo ************************************************************
echo.
set /p OK=Type YES and press Enter to continue:
if /I not "%OK%"=="YES" (
  echo Cancelled.
  pause
  exit /b 0
)

echo.
echo 1. Phone fully off, cable unplugged.
echo 2. Let the command wait for the device.
echo 3. Hold BOTH volume keys and plug the cable in, keep holding 10-15 s.
echo.
echo === Waiting for BROM (da seccfg unlock)... ===
cd mtkclient
python mtk.py da seccfg unlock

echo.
echo If it reports success:
echo   - hold power to boot the phone
echo   - you will see the orange-state warning for a few seconds
echo   - the phone wipes itself and boots Android setup ^(slow the first time^)
pause
