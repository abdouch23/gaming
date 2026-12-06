#!/usr/bin/env python3
"""Repeatable compositor scenario (Phase A baseline).

Boots ZarqaaOS in QEMU, opens a multi-window desktop with QMP key presses,
moves the pointer, cycles focus, then aggregates the `ZSR stats` and
`ZR frame` lines the kernel prints every 5 seconds.

Usage:
  tools/zsr_bench.py [--windows 12] [--seconds 20] [--json out.json]
"""
import argparse
import json
import re
import statistics
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from gpu_bench import SerialCapture, Qmp, find_qemu, wait_for, ROOT, ISO  # noqa: E402

SERIAL_TCP_PORT = 5558
QMP_PORT = 4445
SERIAL = ROOT / "build" / "zsr_bench_serial.log"

STATS_RE = re.compile(
    r"ZSR stats: frames=(\d+) windows=(\d+) dmg_avg=(\d+) dmg_max=(\d+) "
    r"regions=(\d+) px_per_frame=(\d+) full=(\d+)\(scene=(\d+) request=(\d+) "
    r"overflow=(\d+) game=(\d+)\) intro=(\d+) free_pages=(\d+)")
PHASE_RE = re.compile(
    r"ZSR phase: tick_us=(\d+) build_us=(\d+) present_us=(\d+) render_us=(\d+) \| "
    r"max tick=(\d+) build=(\d+) present=(\d+) render=(\d+) us")
RENDER_RE = re.compile(r"ZSR render: p50=(\d+) p99=(\d+) max=(\d+) us n=(\d+)")
OCC_RE = re.compile(
    r"ZSR occ: seen=(\d+) occluded=(\d+) frags=(\d+)(?: cache_frames=(\d+))?")
FRAME_RE = re.compile(
    r"ZR frame: work p50=(\d+) p99=(\d+) max=(\d+) us \| "
    r"interval p50=(\d+) p99=(\d+) max=(\d+) ms")


def qcode(q, *keys):
    q.cmd("send-key", keys=[{"type": "qcode", "data": k} for k in keys])


SCREEN_W, SCREEN_H = 1280, 720


def abs_move(q, x, y):
    x = max(0, min(SCREEN_W - 1, x))
    y = max(0, min(SCREEN_H - 1, y))
    q.cmd("input-send-event", events=[
        {"type": "abs", "data": {"axis": "x", "value": x * 32767 // (SCREEN_W - 1)}},
        {"type": "abs", "data": {"axis": "y", "value": y * 32767 // (SCREEN_H - 1)}},
    ])


def sweep(q, steps):
    """Deterministic absolute pointer path (relative events can be dropped)."""
    t0 = time.time()
    for i in range(steps):
        x = 240 + (i * 19) % 800
        y = 150 + (i * 11) % 380
        abs_move(q, x, y)
        time.sleep(0.03)


def click_at(q, x, y):
    """Click with a 2 px nudge: the absolute tablet only emits a report when the
    position changes, so a perfectly still click can be invisible to the OS."""
    abs_move(q, x, y)
    time.sleep(0.15)
    q.cmd("input-send-event", events=[
        {"type": "btn", "data": {"down": True, "button": "left"}}])
    time.sleep(0.15)
    abs_move(q, x + 2, y)
    time.sleep(0.15)
    q.cmd("input-send-event", events=[
        {"type": "btn", "data": {"down": False, "button": "left"}}])
    time.sleep(0.2)
    abs_move(q, x, y)
    time.sleep(0.15)


def open_windows(q, windows):
    # Two F2 presses: File Manager, Notepad+, Terminal, Settings, Task Manager,
    # Calendar. A third F2 press would open the 3D Cube Benchmark, whose
    # continuous software rendering dominates every metric and is not a window
    # management workload. The rest are static Terminal windows from the dock.
    for _ in range(2):
        qcode(q, "f2")
        time.sleep(1.5)
    qcode(q, "f6")
    time.sleep(1.5)

    # Seven windows so far. The Launchpad (F7) covers the dock, so open the rest
    # as Terminal windows from the dock first: pointer starts centered, move to
    # the Terminal icon (385,700) once, then click in place.
    abs_move(q, 385, 700)
    time.sleep(0.6)
    for _ in range(max(0, windows - 7)):
        click_at(q, 385, 700)
        time.sleep(1.4)


def exercise(q, seconds, drag=False):
    if drag:
        # Press the focused calculator titlebar and drag it back and forth.
        # Every frame damages the old and the new window footprint.
        abs_move(q, 415, 90)
        time.sleep(0.3)
        q.cmd("input-send-event", events=[
            {"type": "btn", "data": {"down": True, "button": "left"}}])
        time.sleep(0.15)
        end = time.time() + seconds
        i = 0
        while time.time() < end:
            x = 320 + (i * 37) % 560
            y = 110 + (i * 13) % 260
            abs_move(q, x, y)
            i += 1
            time.sleep(0.03)
        q.cmd("input-send-event", events=[
            {"type": "btn", "data": {"down": False, "button": "left"}}])
        time.sleep(0.4)
        return

    # Pointer motion over the desktop, then focus cycling between windows.
    t_end = time.time() + seconds * 0.5
    while time.time() < t_end:
        sweep(q, 30)
    for _ in range(10):
        qcode(q, "f5")
        time.sleep(0.4)
        sweep(q, 10)

    t_end = time.time() + seconds * 0.5
    while time.time() < t_end:
        sweep(q, 30)


def parse(text):
    out = {
        "samples": 0, "frames": 0, "windows_max": 0, "dmg_avg": [], "dmg_max": 0,
        "px_per_frame": [], "full_total": 0, "full_scene": 0, "full_intro": 0,
        "full_overflow": 0, "full_request": 0, "full_game": 0,
        "free_pages_min": None,
        "work_p50_us": [], "work_p99_us": [], "work_max_us": [],
        "gap_p99_ms": [],
        "phase_tick_us": [], "phase_build_us": [], "phase_present_us": [],
        "phase_render_us": [], "phase_max_us": 0,
        "render_p50_us": [], "render_p99_us": [], "render_max_us": [],
        "win_seen": 0, "win_occluded": 0, "frag_total": 0, "cache_frames": 0,
    }
    for line in text.splitlines():
        m = STATS_RE.search(line)
        if m:
            g = [int(x) for x in m.groups()]
            out["samples"] += 1
            out["frames"] += g[0]
            out["windows_max"] = max(out["windows_max"], g[1])
            out["dmg_avg"].append(g[2])
            out["dmg_max"] = max(out["dmg_max"], g[3])
            out["px_per_frame"].append(g[5])
            out["full_total"] += g[6]
            out["full_scene"] += g[7]
            out["full_request"] += g[8]
            out["full_overflow"] += g[9]
            out["full_game"] += g[10]
            out["full_intro"] += g[11]
            free = g[12]
            if out["free_pages_min"] is None or free < out["free_pages_min"]:
                out["free_pages_min"] = free
            continue
        m = OCC_RE.search(line)
        if m:
            g = [int(x) for x in m.groups()]
            out["win_seen"] += g[0]
            out["win_occluded"] += g[1]
            out["frag_total"] += g[2]
            if g[3] is not None:
                out["cache_frames"] += g[3]
            continue
        m = RENDER_RE.search(line)
        if m:
            g = [int(x) for x in m.groups()]
            out["render_p50_us"].append(g[0])
            out["render_p99_us"].append(g[1])
            out["render_max_us"].append(g[2])
            continue
        m = PHASE_RE.search(line)
        if m:
            g = [int(x) for x in m.groups()]
            out["phase_tick_us"].append(g[0])
            out["phase_build_us"].append(g[1])
            out["phase_present_us"].append(g[2])
            out["phase_render_us"].append(g[3])
            out["phase_max_us"] = max(out["phase_max_us"], g[4], g[5], g[6], g[7])
            continue
        m = FRAME_RE.search(line)
        if m:
            g = [int(x) for x in m.groups()]
            out["work_p50_us"].append(g[0])
            out["work_p99_us"].append(g[1])
            out["work_max_us"].append(g[2])
            out["gap_p99_ms"].append(g[4])
    return out


def summarize(p):
    def med(xs):
        return statistics.median(xs) if xs else 0
    return {
        "frames": p["frames"],
        "windows_max": p["windows_max"],
        "dmg_rects_avg": med(p["dmg_avg"]),
        "dmg_rects_max": p["dmg_max"],
        "pixels_per_frame_median": med(p["px_per_frame"]),
        "full_redraw_frames": p["full_total"],
        "full_redraw_frames_per_1000": round(
            1000.0 * p["full_total"] / p["frames"], 1) if p["frames"] else 0,
        "full_redraw_requests_by_reason": {
            "scene_change": p["full_scene"], "damage_overflow": p["full_overflow"],
            "request": p["full_request"], "game": p["full_game"],
        },
        "intro_repaints": p["full_intro"],
        "work_p50_us_median": med(p["work_p50_us"]),
        "work_p99_us_max": max(p["work_p99_us"]) if p["work_p99_us"] else 0,
        "work_max_us": max(p["work_max_us"]) if p["work_max_us"] else 0,
        "gap_p99_ms_max": max(p["gap_p99_ms"]) if p["gap_p99_ms"] else 0,
        "free_pages_min": p["free_pages_min"],
        "phase_avg_us": {
            "tick": med(p["phase_tick_us"]),
            "build": med(p["phase_build_us"]),
            "present": med(p["phase_present_us"]),
            "render": med(p["phase_render_us"]),
        },
        "phase_max_us": p["phase_max_us"],
        "render_p50_us_max": max(p["render_p50_us"]) if p["render_p50_us"] else 0,
        "render_p99_us_max": max(p["render_p99_us"]) if p["render_p99_us"] else 0,
        "render_max_us": max(p["render_max_us"]) if p["render_max_us"] else 0,
        "occlusion": {
            "windows_seen": p["win_seen"],
            "windows_fully_occluded": p["win_occluded"],
            "visible_fragments": p["frag_total"],
            "cache_frames": p["cache_frames"],
        },
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--windows", type=int, default=12)
    ap.add_argument("--seconds", type=float, default=20.0)
    ap.add_argument("--json", type=Path, default=None)
    ap.add_argument("--drag", action="store_true",
                    help="drag the focused window instead of moving the pointer")
    ap.add_argument("--cache-on", action="store_true",
                    help="enable the experimental window frame cache for comparison")
    ap.add_argument("--no-shadow", action="store_true",
                    help="disable the 9-slice shadow cache for comparison")
    ap.add_argument("--timeout", type=float, default=120.0)
    args = ap.parse_args()

    if not ISO.is_file():
        print(f"missing ISO: {ISO}", file=sys.stderr)
        return 2
    if SERIAL.exists():
        SERIAL.unlink()
    SERIAL.parent.mkdir(parents=True, exist_ok=True)

    capture = SerialCapture(SERIAL, SERIAL_TCP_PORT)
    cmd = [
        find_qemu(), "-accel", "tcg,thread=multi", "-smp", "2", "-cpu", "max",
        "-m", "2G", "-M", "q35", "-bios", str(ROOT / "ovmf" / "OVMF.fd"),
        "-device", "virtio-vga", "-display", "sdl",
        "-device", "qemu-xhci,id=xhci", "-device", "usb-tablet,bus=xhci.0",
        "-cdrom", str(ISO),
        "-drive", f"file=fat:rw:{ROOT / 'fat_root'},format=raw,media=disk,if=ide,index=0",
        "-no-reboot", "-no-shutdown",
        "-serial", f"tcp:127.0.0.1:{SERIAL_TCP_PORT}",
        "-qmp", f"tcp:127.0.0.1:{QMP_PORT},server,nowait",
    ]
    proc = subprocess.Popen(cmd, cwd=str(ROOT),
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    marker = 0
    try:
        if not wait_for_capture(capture, b"All subsystems initialized", args.timeout):
            print("boot milestone missing", file=sys.stderr)
            return 1
        q = Qmp(QMP_PORT)
        time.sleep(3.0)
        if args.cache_on:
            qcode(q, "ctrl", "alt", "c")
            time.sleep(0.4)
        if args.no_shadow:
            qcode(q, "ctrl", "alt", "s")
            time.sleep(0.4)
        open_windows(q, args.windows)

        # Warm-up report first: it resets the counters so the final numbers
        # cover steady-state interaction, not window creation.
        time.sleep(2.0)
        before = capture.bytes().count(b"ZSR stats:")
        qcode(q, "ctrl", "alt", "r")
        end = time.time() + 20.0
        while time.time() < end and capture.bytes().count(b"ZSR stats:") == before:
            sweep(q, 5)
            time.sleep(0.2)
        marker = len(capture.bytes())

        exercise(q, args.seconds, drag=args.drag)

        before = capture.bytes().count(b"ZSR stats:")
        qcode(q, "ctrl", "alt", "r")
        end = time.time() + 20.0
        while time.time() < end and capture.bytes().count(b"ZSR stats:") == before:
            sweep(q, 5)
            time.sleep(0.2)
        q.cmd("quit")
    finally:
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        capture.stop()

    # Only the steady-state segment (after the warm-up report) is summarized.
    full = capture.bytes()
    text = full[marker:].decode(errors="replace") if marker else full.decode(errors="replace")
    SERIAL.write_text(full.decode(errors="replace"), errors="replace")
    parsed = parse(text)
    summary = summarize(parsed)
    print(json.dumps(summary, indent=2))
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps({"summary": summary, "raw": parsed},
                                        indent=2) + "\n")
        print(f"json: {args.json}")
    return 0 if parsed["samples"] else 1


def wait_for_capture(capture, needle, timeout):
    end = time.time() + timeout
    while time.time() < end:
        if needle in capture.bytes():
            return True
        time.sleep(0.25)
    return False


if __name__ == "__main__":
    raise SystemExit(main())
