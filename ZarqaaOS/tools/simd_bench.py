#!/usr/bin/env python3
"""Boot ZarqaaOS and run the in-kernel SIMD fill/copy microbenchmark.

Sends Ctrl+Alt+M and prints the `ZSR SIMD:` line. The benchmark compares the
SSE2 helpers with volatile scalar loops (a compiler-proof non-SIMD baseline).
"""
import argparse
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from gpu_bench import SerialCapture, Qmp, find_qemu, ROOT, ISO  # noqa: E402

SERIAL_PORT = 5559
QMP_PORT = 4446


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--timeout", type=float, default=90.0)
    args = ap.parse_args()
    if not ISO.is_file():
        print(f"missing ISO: {ISO}", file=sys.stderr)
        return 2

    ser = ROOT / "build" / "simd_serial.log"
    cap = SerialCapture(ser, SERIAL_PORT)
    cmd = [
        find_qemu(), "-accel", "tcg,thread=multi", "-smp", "2", "-cpu", "max",
        "-m", "2G", "-M", "q35", "-bios", str(ROOT / "ovmf" / "OVMF.fd"),
        "-device", "virtio-vga", "-display", "sdl",
        "-device", "qemu-xhci,id=xhci", "-device", "usb-tablet,bus=xhci.0",
        "-cdrom", str(ISO),
        "-drive", f"file=fat:rw:{ROOT / 'fat_root'},format=raw,media=disk,if=ide,index=0",
        "-no-reboot", "-no-shutdown",
        "-serial", f"tcp:127.0.0.1:{SERIAL_PORT}",
        "-qmp", f"tcp:127.0.0.1:{QMP_PORT},server,nowait",
    ]
    import subprocess
    proc = subprocess.Popen(cmd, cwd=str(ROOT),
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        end = time.time() + args.timeout
        while time.time() < end and b"All subsystems initialized" not in cap.bytes():
            time.sleep(0.3)
        if b"All subsystems initialized" not in cap.bytes():
            print("boot failed", file=sys.stderr)
            return 1
        q = Qmp(QMP_PORT)
        time.sleep(1.0)
        q.cmd("send-key", keys=[{"type": "qcode", "data": "ctrl"},
                                {"type": "qcode", "data": "alt"},
                                {"type": "qcode", "data": "m"}])
        end = time.time() + 40
        while time.time() < end and b"ZSR SIMD:" not in cap.bytes():
            time.sleep(0.3)
        text = cap.bytes().decode(errors="replace")
        line = next((l for l in text.splitlines() if "ZSR SIMD:" in l), None)
        if not line:
            print("no SIMD log", file=sys.stderr)
            return 1
        print(line)
        q.cmd("quit")
        return 0
    finally:
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        cap.stop()


if __name__ == "__main__":
    raise SystemExit(main())
