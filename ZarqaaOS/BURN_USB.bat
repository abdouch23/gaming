@echo off
setlocal EnableExtensions
cd /d "%~dp0"
if not exist "dist\*.iso" (
  echo [ERROR] No ISO found. Run BUILD_ISO.bat first.
  if not defined CI pause
  exit /b 1
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\burn_usb.ps1"
set "RC=%ERRORLEVEL%"
if not defined CI pause
exit /b %RC%
