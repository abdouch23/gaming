@echo off
title Zarqaa OS - Auto Build and Run (Virgl 3D / OpenGL)
rem Build the folder this script lives in, not a hard-coded copy
cd /d "%~dp0"
set "ZARQAA_DIR=%~dp0"
if not defined MSYS_BASH set "MSYS_BASH=C:\Users\ipiou\Downloads\msys64\usr\bin\bash.exe"

echo ===================================================
echo [1/2] Compiling Zarqaa OS and Building ISO...
echo ===================================================
"%MSYS_BASH%" -l -c "cd \"$(cygpath -u \"$ZARQAA_DIR\")\" && ./tools/build_iso.sh --no-publish"

if %ERRORLEVEL% NEQ 0 (
    echo [ERROR] Build failed! Check compiler messages above.
    pause
    exit /b %ERRORLEVEL%
)

echo ===================================================
echo [2/2] Launching Zarqaa OS with Virgl 3D acceleration
echo       -device virtio-vga-gl  +  -display sdl,gl=on
echo       Debug keys: F9 clear  F10 selftest  F11 probe  F12 demo
echo ===================================================
"C:\Program Files\qemu\qemu-system-x86_64.exe" -accel tcg,thread=multi -smp 2 -cpu max -m 2G -M q35 -bios ovmf/OVMF.fd -device virtio-vga-gl -display sdl,gl=on -device qemu-xhci,id=xhci -device usb-mouse,bus=xhci.0 -cdrom build/zarqaaos.iso -drive file=fat:rw:fat_root,format=raw,media=disk,if=ide,index=0 -no-reboot -no-shutdown -serial file:qemu_serial.log -netdev user,id=u1 -device rtl8139,netdev=u1 -audiodev dsound,id=snd0 -machine pcspk-audiodev=snd0 -device AC97,audiodev=snd0 -qmp tcp:127.0.0.1:4444,server,nowait
