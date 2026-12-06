#!/usr/bin/env python3
"""Boot the built ISO headless under UEFI and capture desktop screenshots.

Usage: tools/qemu_shot.py OUT_PREFIX [--wait SECONDS] [--early SECONDS NAME ...]
                          [--locked] [--action "move X Y" ...]

The desktop starts behind the lock screen. After boot the tool clicks "Enter
Zarqaa Workspace" so existing actions keep working; pass --locked to stay on
the lock screen (build with ZARQAA_EXTRA_CFLAGS=-DZSR_NO_LOCK to skip it).
--early SECONDS NAME saves OUT_PREFIX-NAME.png SECONDS after QEMU starts,
whatever the boot state (repeatable; use it for the boot card).

Each --action runs after boot, in order. Actions:
  shot NAME        save OUT_PREFIX-NAME.png
  move X Y         absolute pointer move (screen pixels)
  click X Y        move + left click
  drag X1 Y1 X2 Y2 press at 1, move in steps, release at 2
  sleep S          wait S seconds
  unlock           click the lock-screen button
  dragstart X Y / dragmove X Y / dragend   hold the button across shots
  key NAME         press a key by QMP qcode (e.g. ret)
  combo A B C      press keys together, then release in reverse order
A final screenshot OUT_PREFIX-final.png is always taken.
Requires qemu-system-x86_64 and ImageMagick `convert`.
"""
import json
import os
import shlex
import socket
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SCREEN_W, SCREEN_H = 1280, 720
LOCK_BUTTON = (640, 488)


class QMP:
    def __init__(self, path):
        for _ in range(100):
            try:
                self.s = socket.socket(socket.AF_UNIX)
                self.s.connect(path)
                break
            except OSError:
                time.sleep(0.1)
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

    def move(self, x, y):
        ax = int(x * 0x7FFF / (SCREEN_W - 1))
        ay = int(y * 0x7FFF / (SCREEN_H - 1))
        self.cmd("input-send-event", events=[
            {"type": "abs", "data": {"axis": "x", "value": ax}},
            {"type": "abs", "data": {"axis": "y", "value": ay}}])

    def click(self, x, y):
        self.move(x, y)
        time.sleep(0.3)
        for down in (True, False):
            self.cmd("input-send-event", events=[
                {"type": "btn", "data": {"down": down, "button": "left"}}])
            time.sleep(0.15)

    def key(self, qcode):
        for down in (True, False):
            self.cmd("input-send-event", events=[
                {"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": qcode}}}])
            time.sleep(0.1)

    def drag(self, x1, y1, x2, y2, steps=12):
        self.move(x1, y1)
        time.sleep(0.3)
        self.cmd("input-send-event", events=[
            {"type": "btn", "data": {"down": True, "button": "left"}}])
        time.sleep(0.2)
        for i in range(1, steps + 1):
            self.move(x1 + (x2 - x1) * i // steps, y1 + (y2 - y1) * i // steps)
            time.sleep(0.08)
        time.sleep(0.2)
        self.cmd("input-send-event", events=[
            {"type": "btn", "data": {"down": False, "button": "left"}}])
        time.sleep(0.2)

    def combo(self, *qcodes):
        for key in qcodes:
            self.cmd("input-send-event", events=[{"type": "key", "data": {
                "down": True, "key": {"type": "qcode", "data": key}}}])
            time.sleep(0.05)
        for key in reversed(qcodes):
            self.cmd("input-send-event", events=[{"type": "key", "data": {
                "down": False, "key": {"type": "qcode", "data": key}}}])
            time.sleep(0.05)

    def shot(self, png):
        ppm = png[:-4] + ".ppm"
        self.cmd("screendump", filename=ppm)
        time.sleep(0.5)
        subprocess.run(["convert", ppm, png], check=True)
        os.remove(ppm)
        print("saved", png)


def start_qemu(serial, smp=2):
    """Start QEMU on the built ISO. Holds an exclusive host-wide lock so
    concurrent callers (parallel worktrees) never overlap QEMU runs, which
    would both contend for CPUs and skew frame timings. Returns
    (process, qmp_socket_path, lock_file)."""
    import fcntl
    lock = open("/tmp/zarqaa_qemu.lock", "w")
    fcntl.flock(lock, fcntl.LOCK_EX)
    sock = f"/tmp/zarqaa_qmp_{os.getpid()}.sock"
    if os.path.exists(sock):
        os.remove(sock)
    cmd = [
        "qemu-system-x86_64", "-accel", "tcg,thread=multi", "-smp", str(smp), "-cpu", "max",
        "-m", "2G", "-M", "q35", "-bios", os.path.join(ROOT, "ovmf/OVMF.fd"),
        "-device", "virtio-vga", "-device", "qemu-xhci,id=xhci",
        "-device", "usb-tablet,bus=xhci.0",
        "-cdrom", os.path.join(ROOT, "build/zarqaaos.iso"),
        "-drive", "file=fat:rw:" + os.path.join(ROOT, "fat_root") + ",format=raw,media=disk,if=ide,index=0",
        "-no-reboot", "-display", "none", "-serial", "file:" + serial,
        "-qmp", "unix:" + sock + ",server,nowait"]
    cmd.extend(shlex.split(os.environ.get("QEMU_EXTRA", "")))
    qemu = subprocess.Popen(cmd,
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return qemu, sock, lock


def stop_qemu(qemu, lock):
    qemu.kill()
    qemu.wait()
    lock.close()


def wait_for_desktop(q, serial, timeout=90.0, unlock=True):
    """Block until the compositor reports frames, then dismiss the lock screen."""
    deadline = time.time() + timeout
    while time.time() < deadline:
        time.sleep(1)
        try:
            if "ZR PERF" in open(serial, errors="replace").read():
                time.sleep(4)
                if unlock:
                    q.click(*LOCK_BUTTON)
                    time.sleep(1.5)
                return True
        except FileNotFoundError:
            pass
    return False


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    prefix = os.path.abspath(sys.argv[1])
    wait, actions, args, smp = 70.0, [], sys.argv[2:], 2
    early, locked = [], False
    while args:
        a = args.pop(0)
        if a == "--smp":
            smp = int(args.pop(0))
        elif a == "--wait":
            wait = float(args.pop(0))
        elif a == "--early":
            early.append((float(args.pop(0)), args.pop(0)))
        elif a == "--locked":
            locked = True
        elif a == "--action":
            actions.append(args.pop(0).split())
    serial = prefix + "-serial.log"
    qemu, sock, lock = start_qemu(serial, smp=smp)
    try:
        q = QMP(sock)
        start = time.time()
        deadline = start + wait
        early.sort()
        booted = False
        while time.time() < deadline:
            time.sleep(0.25)
            while early and time.time() - start >= early[0][0]:
                q.shot(f"{prefix}-{early.pop(0)[1]}.png")
            try:
                if int(time.time() * 4) % 8 == 0 and \
                        "ZR PERF" in open(serial, errors="replace").read():
                    booted = True
                    break
            except FileNotFoundError:
                pass
        for t, name in early:
            q.shot(f"{prefix}-{name}.png")
        if booted:
            time.sleep(4)
        if booted and not locked:
            q.click(*LOCK_BUTTON)
            time.sleep(1.5)
        for act in actions:
            if act[0] == "shot":
                q.shot(f"{prefix}-{act[1]}.png")
            elif act[0] == "move":
                q.move(int(act[1]), int(act[2]))
            elif act[0] == "click":
                q.click(int(act[1]), int(act[2]))
            elif act[0] == "drag":
                q.drag(*[int(v) for v in act[1:5]])
            elif act[0] == "dragstart":
                q.move(int(act[1]), int(act[2]))
                time.sleep(0.3)
                q.cmd("input-send-event", events=[
                    {"type": "btn", "data": {"down": True, "button": "left"}}])
                time.sleep(0.3)
            elif act[0] == "dragmove":
                q.move(int(act[1]), int(act[2]))
                time.sleep(0.6)
            elif act[0] == "dragend":
                q.cmd("input-send-event", events=[
                    {"type": "btn", "data": {"down": False, "button": "left"}}])
                time.sleep(0.5)
            elif act[0] == "unlock":
                q.click(*LOCK_BUTTON)
            elif act[0] == "key":
                q.key(act[1])
            elif act[0] == "combo":
                q.combo(*act[1:])
            elif act[0] == "sleep":
                time.sleep(float(act[1]))
        time.sleep(1)
        q.shot(prefix + "-final.png")
    finally:
        stop_qemu(qemu, lock)
    return 0


if __name__ == "__main__":
    sys.exit(main())
