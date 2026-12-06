#!/usr/bin/env python3
"""Boot build/zarqaaos.iso without VirGL and exercise the ZR CPU backend.

usage: tools/test_zr_soft_qemu.py
For each display (virtio-vga 2D, plain std VGA): wait for the desktop, press
F10 (ZR self-test) and F4 (rotating cube), take a screenshot, press F3 (centre
probe), then check the serial log. Screenshots land in build/zr_soft_test/.
"""
import json
import os
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "zr_soft_test")
ISO = os.path.join(ROOT, "build", "zarqaaos.iso")


class Qmp:
    def __init__(self, path):
        self.s = socket.socket(socket.AF_UNIX)
        for _ in range(100):
            try:
                self.s.connect(path)
                break
            except OSError:
                time.sleep(0.2)
        self.f = self.s.makefile("rw")
        self.f.readline()
        self.cmd("qmp_capabilities")

    def cmd(self, name, **args):
        self.f.write(json.dumps({"execute": name, "arguments": args}) + "\n")
        self.f.flush()
        while True:
            msg = json.loads(self.f.readline())
            if "return" in msg or "error" in msg:
                return msg

    def key(self, qcode):
        self.cmd("send-key", keys=[{"type": "qcode", "data": qcode}])


def wait_for(log, text, timeout):
    end = time.time() + timeout
    while time.time() < end:
        if os.path.exists(log) and text in open(log, "rb").read().decode("latin-1"):
            return True
        time.sleep(1)
    return False


def run(name, display_args):
    log = os.path.join(OUT, name + ".log")
    sock = os.path.join(OUT, name + ".qmp")
    qemu = subprocess.Popen(
        ["qemu-system-x86_64", "-accel", "tcg", "-smp", "2", "-cpu", "max", "-m", "2G",
         "-M", "q35", "-bios", os.path.join(ROOT, "ovmf", "OVMF.fd"), "-display", "none",
         "-no-reboot", "-cdrom", ISO, "-serial", "file:" + log,
         "-qmp", "unix:%s,server,nowait" % sock] + display_args,
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    shots = []
    try:
        q = Qmp(sock)
        if not wait_for(log, "ZR PERF", 240):
            return False, shots, "desktop never came up"
        time.sleep(3)
        q.key("f10")
        wait_for(log, "ZR soft selftest: ", 60)
        time.sleep(2)
        q.key("f4")
        time.sleep(8)
        ppm = os.path.join(OUT, name + "_cube.ppm")
        q.cmd("screendump", filename=ppm)
        time.sleep(1)
        q.key("f3")
        time.sleep(2)
        q.key("f4")                      # back to the desktop
        time.sleep(4)
        desk = os.path.join(OUT, name + "_desktop_after.ppm")
        q.cmd("screendump", filename=desk)
        time.sleep(1)
        for p in (ppm, desk):
            png = p[:-4] + ".png"
            subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", p, png])
            shots.append(png)
        q.cmd("quit")
    finally:
        try:
            qemu.wait(timeout=20)
        except subprocess.TimeoutExpired:
            qemu.kill()
    return True, shots, ""


def check(log, name, needle):
    ok = needle in open(log, "rb").read().decode("latin-1")
    print(("  PASS  " if ok else "  FAIL  ") + name)
    return ok


def main():
    os.makedirs(OUT, exist_ok=True)
    fail = False
    for name, disp in (("virtio2d", ["-device", "virtio-vga"]), ("stdvga", ["-vga", "std"])):
        ok, shots, why = run(name, disp)
        log = os.path.join(OUT, name + ".log")
        print(name + ":")
        if not ok:
            print("  FAIL  " + why)
            fail = True
            continue
        fail |= not check(log, "CPU backend selected", "ZR 3D API on the CPU rasterizer")
        fail |= not check(log, "self-test passes", "ZR soft selftest: PASS")
        fail |= not check(log, "cube demo starts", "ZR 3D demo: ON")
        text = open(log, "rb").read().decode("latin-1")
        probe = [l for l in text.splitlines() if "ZR 3D probe" in l]
        bg = "ff101820"
        lit = bool(probe) and bg not in probe[-1] and "center=" in probe[-1]
        print(("  PASS  " if lit else "  FAIL  ") + "cube covers the centre pixel: " + (probe[-1] if probe else "no probe"))
        fail |= not lit
        for l in text.splitlines():
            if "fillrate" in l or "FAIL" in l:
                print("    " + l.strip())
        print("    screenshots: " + ", ".join(os.path.relpath(s, ROOT) for s in shots))
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
