#!/usr/bin/env python3
"""Multitasking performance benchmark for the live desktop under QEMU.

Boots build/zarqaaos.iso, unlocks, then runs fixed phases:
  idle    10 s on the empty desktop
  launch  opens 5 apps from the dock, 3 s apart
  busy    10 s idle with all windows open
  drag    drags the focused window over the others for ~12 s
  settle  8 s idle
Serial output is segmented by file offset at each phase boundary and the
compositor's own statistics are parsed per phase:
  ZR PERF: <fps>                               (every 2 s)
  ZR frame: work p50 p99 max us | interval ... (every 5 s)

Usage: tools/perf_multitask.py [--out DIR] [--json FILE] [--check]
--check enforces the thresholds in THRESHOLDS and exits 1 on regression.
Runs take about 2.5 minutes on QEMU TCG. QEMU runs are serialized host-wide
(see qemu_shot.start_qemu), so numbers from parallel worktrees stay comparable.
"""
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qemu_shot  # noqa: E402

DOCK_Y = 662
DOCK_APPS = [305, 371, 437, 503, 569]   # Word, Studio, Files, Calculator, Gallery
# Targets for this codebase on QEMU TCG with -smp 2. Tightened as phases land.
THRESHOLDS = {
    "drag.min_fps": 40,
    "drag.frame_max_ms": 60,
    "launch.min_fps": 35,
    "launch.frame_max_ms": 80,
    "busy.min_fps": 55,
}

FPS_RE = re.compile(r"ZR PERF: (\d+) fps")
FRAME_RE = re.compile(r"ZR frame: work p50=(\d+) p99=(\d+) max=(\d+) us \| interval p50=(\d+) p99=(\d+) max=(\d+) ms")


def parse(text):
    fps = [int(m) for m in FPS_RE.findall(text)]
    frames = [tuple(map(int, m)) for m in FRAME_RE.findall(text)]
    out = {"samples_fps": fps}
    if fps:
        out["min_fps"] = min(fps)
        out["avg_fps"] = round(sum(fps) / len(fps), 1)
    if frames:
        out["frame_p99_ms"] = round(max(f[1] for f in frames) / 1000, 1)
        out["frame_max_ms"] = round(max(f[2] for f in frames) / 1000, 1)
        out["interval_p99_ms"] = max(f[4] for f in frames)
    return out


def main():
    args = sys.argv[1:]
    out_dir, json_path, check = "/tmp/perf", None, False
    while args:
        a = args.pop(0)
        if a == "--out":
            out_dir = args.pop(0)
        elif a == "--json":
            json_path = args.pop(0)
        elif a == "--check":
            check = True
    os.makedirs(out_dir, exist_ok=True)
    serial = os.path.join(out_dir, "perf-serial.log")
    if os.path.exists(serial):
        os.remove(serial)

    qemu, sock, lock = qemu_shot.start_qemu(serial)
    marks = {}

    def mark(name):
        try:
            marks[name] = os.path.getsize(serial)
        except FileNotFoundError:
            marks[name] = 0

    try:
        q = qemu_shot.QMP(sock)
        if not qemu_shot.wait_for_desktop(q, serial):
            print("FAIL: desktop never came up")
            return 1
        mark("idle")
        time.sleep(10)
        mark("launch")
        for x in DOCK_APPS:
            q.click(x, DOCK_Y)
            time.sleep(3)
        time.sleep(3)
        mark("busy")
        time.sleep(10)
        q.shot(os.path.join(out_dir, "perf-busy.png"))
        mark("drag")
        t_end = time.time() + 12
        flip = False
        while time.time() < t_end:
            if flip:
                q.drag(700, 260, 460, 140, steps=16)
            else:
                q.drag(460, 140, 700, 260, steps=16)
            flip = not flip
        mark("settle")
        time.sleep(8)
        mark("end")
    finally:
        qemu_shot.stop_qemu(qemu, lock)

    raw = open(serial, "rb").read()
    data = raw.decode("utf-8", "replace")
    names = ["idle", "launch", "busy", "drag", "settle"]
    report = {}
    order = names + ["end"]
    for i, n in enumerate(names):
        seg = raw[marks[n]:marks[order[i + 1]]].decode("utf-8", "replace")
        report[n] = parse(seg)
    launched = len(re.findall(r"\[Desktop\] Launching", data))
    report["apps_launched"] = launched

    print(json.dumps(report, indent=1))
    if json_path:
        with open(json_path, "w") as f:
            json.dump(report, f, indent=1)

    failed = []
    for key, limit in THRESHOLDS.items():
        phase, metric = key.split(".")
        val = report.get(phase, {}).get(metric)
        if val is None:
            continue
        bad = val < limit if metric.startswith("min") else val > limit
        if bad:
            failed.append(f"{key}={val} (limit {limit})")
    if failed:
        print("PERF " + ("FAIL" if check else "WARN") + ": " + "; ".join(failed))
    else:
        print("PERF OK")
    return 1 if (check and failed) else 0


if __name__ == "__main__":
    sys.exit(main())
