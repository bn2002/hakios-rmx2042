@echo off
REM Set up mtkclient on Windows. Run once.
setlocal
cd /d "%~dp0"

echo.
echo === Python ===
python --version
if errorlevel 1 (
  echo [ERROR] Python is not on PATH. Install Python 3.11 or 3.12 from python.org and tick "Add to PATH".
  pause
  exit /b 1
)

echo.
echo === Git ===
git --version
if errorlevel 1 (
  echo [ERROR] Git not found. Install Git for Windows and run this again.
  pause
  exit /b 1
)

echo.
echo === mtkclient ===
if not exist mtkclient (
  git clone https://github.com/bkerler/mtkclient
  git -C mtkclient checkout f591dcffa90684ea6e6973c373dd06a8a0a5c640
) else (
  echo mtkclient already present, skipping clone.
)

echo.
echo === Python requirements ===
cd mtkclient
python -m pip install --upgrade pip
python -m pip install -r requirements.txt
cd ..

echo.
echo === Patching mtkclient (UsbDk + fresh BROM connect) ===
python "%~dp0patch_mtkclient.py" "%~dp0mtkclient"

echo.
echo === UsbDk ===
where UsbDkController >nul 2>nul
if errorlevel 1 (
  echo [WARN] UsbDk not found. Install the 64-bit .msi from
  echo        https://github.com/daynix/UsbDk/releases
  echo        and reboot Windows.
) else (
  echo UsbDk: OK
)

echo.
echo Done. Next: 1_check.bat
pause
