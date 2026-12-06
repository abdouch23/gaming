@echo off
setlocal EnableExtensions
title ZarqaaOS - Build Bootable ISO
cd /d "%~dp0"

if not exist "tools\build_iso.sh" (
  echo [ERROR] tools\build_iso.sh was not found. Run this file from the ZarqaaOS source folder.
  goto :fail
)

rem Allow an explicit MSYS2 bash path, then probe common MSYS2 installations.
if defined MSYS_BASH if exist "%MSYS_BASH%" goto :run
set "MSYS_BASH="
for %%B in (
  "C:\msys64\usr\bin\bash.exe"
  "C:\msys2\usr\bin\bash.exe"
  "%LOCALAPPDATA%\Programs\msys64\usr\bin\bash.exe"
  "%USERPROFILE%\msys64\usr\bin\bash.exe"
  "%USERPROFILE%\Downloads\msys64\usr\bin\bash.exe"
  "%USERPROFILE%\scoop\apps\msys2\current\usr\bin\bash.exe"
) do if exist %%B (
  set "MSYS_BASH=%%~B"
  goto :run
)

for /f "delims=" %%B in ('where bash.exe 2^>nul') do (
  set "MSYS_BASH=%%B"
  goto :run
)

echo [ERROR] MSYS2 bash.exe was not found.
echo Install MSYS2 with the ZarqaaOS build dependencies, or set MSYS_BASH to:
echo   C:\msys64\usr\bin\bash.exe
echo Required tools: make, clang, ld.lld, llvm-ar, NASM, xorriso, tar, Python 3 and core utilities; Limine files must be present in limine folder.
goto :fail

:run
echo.
echo [ZARQAA] Source : %CD%
echo [ZARQAA] Bash   : %MSYS_BASH%
echo [ZARQAA] Action : build, package and verify bootable ISO
echo.
"%MSYS_BASH%" --login -c "bash ./tools/build_iso.sh %*"
set "BUILD_RC=%ERRORLEVEL%"
if not "%BUILD_RC%"=="0" (
  echo.
  echo [ERROR] ISO build failed with exit code %BUILD_RC%.
  echo Review build\build.log and the error messages above.
  goto :fail
)

echo.
echo [SUCCESS] ISO build and verification completed.
echo Output folder: %CD%\dist
if exist "dist" start "" explorer.exe "%CD%\dist"
if not defined CI pause
exit /b 0

:fail
echo.
if not defined CI pause
exit /b 1
