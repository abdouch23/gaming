#!/usr/bin/env python3
"""Boot build/zarqaaos.iso and capture UI screenshots via QMP.

usage: tools/ui_snapshot.py [step ...]
Steps (run in order after the desktop is up):
  shot:NAME          screendump to build/ui_shots/NAME.png
  key:QCODE          press a key (e.g. f7, ret, esc, a)
  keydown:QCODE      hold a key down (e.g. alt for Alt+Tab)
  keyup:QCODE        release a held key
  move:DX,DY         relative mouse move (usb-mouse)
  click              left click
  sleep:SECONDS
Default: shot:desktop key:f7 sleep:3 shot:launchpad
"""
import json
import os
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "build", "ui_shots")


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


def main():
    os.makedirs(OUT, exist_ok=True)
    steps = sys.argv[1:] or ["shot:desktop", "key:f7", "sleep:3", "shot:launchpad"]
    log = os.path.join(OUT, "serial.log")
    sock = os.path.join(OUT, "qmp.sock")
    if os.path.exists(sock):
        os.unlink(sock)
    qemu = subprocess.Popen(
        ["qemu-system-x86_64", "-accel", "tcg", "-smp", "2", "-cpu", "max", "-m", "2G", "-M", "q35",
         "-bios", os.path.join(ROOT, "ovmf", "OVMF.fd"), "-device", "virtio-vga", "-display", "none",
         "-no-reboot", "-cdrom", os.path.join(ROOT, "build", "zarqaaos.iso"),
         "-drive", "file=fat:rw:" + os.path.join(ROOT, "fat_root") + ",format=raw,media=disk,if=ide,index=0",
         "-device", "qemu-xhci,id=xhci", "-device", "usb-mouse,bus=xhci.0",
         "-serial", "file:" + log, "-qmp", "unix:%s,server,nowait" % sock],
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        q = Qmp(sock)
        end = time.time() + 240
        while time.time() < end:
            if os.path.exists(log) and b"ZR PERF" in open(log, "rb").read():
                break
            time.sleep(1)
        time.sleep(4)
        for step in steps:
            kind, _, arg = step.partition(":")
            if kind == "shot":
                ppm = os.path.join(OUT, arg + ".ppm")
                q.cmd("screendump", filename=ppm)
                time.sleep(1)
                subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-i", ppm,
                                os.path.join(OUT, arg + ".png")])
                os.unlink(ppm)
                print("saved", os.path.join("build", "ui_shots", arg + ".png"))
            elif kind == "key":
                q.cmd("send-key", keys=[{"type": "qcode", "data": arg}])
                time.sleep(0.5)
            elif kind in ("keydown", "keyup"):
                q.cmd("input-send-event", events=[
                    {"type": "key", "data": {"down": kind == "keydown",
                                             "key": {"type": "qcode", "data": arg}}}])
                time.sleep(0.4)
            elif kind == "move":
                dx, dy = (int(v) for v in arg.split(","))
                q.cmd("input-send-event", events=[
                    {"type": "rel", "data": {"axis": "x", "value": dx}},
                    {"type": "rel", "data": {"axis": "y", "value": dy}}])
                time.sleep(0.3)
            elif kind == "click":
                for down in (True, False):
                    q.cmd("input-send-event", events=[
                        {"type": "btn", "data": {"down": down, "button": "left"}}])
                    time.sleep(0.15)
                time.sleep(0.5)
            elif kind == "sleep":
                time.sleep(float(arg))
        q.cmd("quit")
    finally:
        try:
            qemu.wait(timeout=20)
        except subprocess.TimeoutExpired:
            qemu.kill()


if __name__ == "__main__":
    main()
