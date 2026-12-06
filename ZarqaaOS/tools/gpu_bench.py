#!/usr/bin/env python3
"""Boot ZarqaaOS in QEMU and collect GPU/frame statistics.

Usage:
  tools/gpu_bench.py [--seconds 10] [--selftest] [--json out.json]

The tool is intentionally host-only: it launches QEMU with the same VirtIO-GPU
surface used by run_os.bat, parses qemu_serial.log, sends F10 when requested,
and reports FPS/errors. It works on Windows and Unix hosts with QEMU on PATH.
"""
import argparse
import json
import os
import socket
import statistics
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ISO = ROOT / "build" / "zarqaaos.iso"
SERIAL = ROOT / "build" / "gpu_bench_serial.log"
SERIAL_TCP_PORT = 5555


class SerialCapture:
    """QEMU's file-backed serial is buffered on Windows. A TCP chardev lets the
    harness read every line as it happens, so recovery/FPS markers are visible
    before QEMU exits (and nothing is lost when the process quits)."""

    def __init__(self, path: Path, port: int):
        self.path = path
        self.lock = threading.Lock()
        self.buf = bytearray()
        self.conn = None
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", port))
        self.sock.listen(1)
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _run(self):
        try:
            self.conn, _ = self.sock.accept()
            with open(self.path, "wb") as f:
                while True:
                    data = self.conn.recv(65536)
                    if not data:
                        break
                    f.write(data)
                    f.flush()
                    with self.lock:
                        self.buf.extend(data)
        except OSError:
            pass

    def bytes(self) -> bytes:
        with self.lock:
            return bytes(self.buf)

    def stop(self):
        try:
            self.sock.close()
        except OSError:
            pass
        try:
            if self.conn:
                self.conn.close()
        except OSError:
            pass
        self.thread.join(timeout=2.0)


def find_qemu() -> str:
    for candidate in (
        r"C:\Program Files\qemu\qemu-system-x86_64.exe",
        "qemu-system-x86_64",
    ):
        if candidate == "qemu-system-x86_64" or Path(candidate).is_file():
            return candidate
    return "qemu-system-x86_64"


class Qmp:
    def __init__(self, port: int, timeout: float = 20.0):
        end = time.time() + timeout
        while True:
            try:
                self.sock = socket.create_connection(("127.0.0.1", port), timeout=2)
                break
            except OSError:
                if time.time() >= end:
                    raise
                time.sleep(0.2)
        self.file = self.sock.makefile("rw", encoding="utf-8", newline="\n")
        self.file.readline()
        self.cmd("qmp_capabilities")

    def cmd(self, name, **args):
        self.file.write(json.dumps({"execute": name, "arguments": args}) + "\n")
        self.file.flush()
        while True:
            msg = json.loads(self.file.readline())
            if "error" in msg:
                raise RuntimeError(msg["error"])
            if "return" in msg:
                return msg["return"]


def wait_for(log: Path, needle: bytes, timeout: float) -> bool:
    end = time.time() + timeout
    while time.time() < end:
        if log.exists() and needle in log.read_bytes():
            return True
        time.sleep(0.25)
    return False


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--seconds", type=float, default=10.0,
                    help="measurement window after boot")
    ap.add_argument("--selftest", action="store_true",
                    help="press F10 and require the 3D selftest to pass")
    ap.add_argument("--json", type=Path, default=None,
                    help="write results as JSON")
    ap.add_argument("--qemu", default=None)
    ap.add_argument("--display", default="sdl",
                    help="QEMU display backend (sdl/gtk/none); sdl produces FPS logs")
    ap.add_argument("--inject", type=int, choices=(0, 1, 2), default=0,
                    help="inject a GPU stall after boot: 1=queue recovery, 2=full device reset")
    ap.add_argument("--mouse", action="store_true",
                    help="wiggle the pointer during measurement (exercises the pipeline)")
    ap.add_argument("--timeout", type=float, default=120.0)
    args = ap.parse_args()

    if not ISO.is_file():
        print(f"missing ISO: {ISO}", file=sys.stderr)
        return 2
    SERIAL.parent.mkdir(parents=True, exist_ok=True)
    if SERIAL.exists():
        SERIAL.unlink()

    qemu = args.qemu or find_qemu()
    qmp_port = 4444
    capture = SerialCapture(SERIAL, SERIAL_TCP_PORT)
    cmd = [
        qemu, "-accel", "tcg,thread=multi", "-smp", "2", "-cpu", "max",
        "-m", "2G", "-M", "q35", "-bios", str(ROOT / "ovmf" / "OVMF.fd"),
        "-device", "virtio-vga", "-display", args.display,
        "-cdrom", str(ISO),
        "-drive", f"file=fat:rw:{ROOT / 'fat_root'},format=raw,media=disk,if=ide,index=0",
        "-no-reboot", "-no-shutdown",
        "-serial", f"tcp:127.0.0.1:{SERIAL_TCP_PORT}",
        "-qmp", f"tcp:127.0.0.1:{qmp_port},server,nowait",
    ]

    proc = subprocess.Popen(cmd, cwd=str(ROOT),
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    result = {"iso": str(ISO), "selftest": False, "fps": [],
              "errors": 0, "frames": 0, "fences_ok": 0, "fences_bad": 0,
              "timeouts": 0, "recover_ok": 0, "recover_fail": 0,
              "pipe_submits": 0, "pipe_waits": 0, "pipe_fast": 0,
              "frame_work_p50_us": 0, "frame_work_p99_us": 0,
              "frame_work_max_us": 0, "frame_interval_p50_ms": 0,
              "frame_interval_p99_ms": 0, "frame_interval_max_ms": 0,
              "inject_mode": args.inject, "recovery_seconds": None,
              "recovery_ok": None, "ok": False}
    try:
        if not wait_for(SERIAL, b"All subsystems initialized", args.timeout):
            print("boot milestone missing (All subsystems initialized)", file=sys.stderr)
            return 1

        q = Qmp(qmp_port)
        time.sleep(3.0)

        if args.inject:
            before = capture.bytes()
            keys = ["ctrl", "alt"]
            if args.inject == 2:
                keys.append("shift")
            keys.append("g")
            t0 = time.time()
            q.cmd("send-key", keys=[{"type": "qcode", "data": k} for k in keys])

            tail = b""
            deadline = time.time() + 15.0
            kick = 0
            while time.time() < deadline:
                # QEMU's idle timer is coarse on Windows; a tiny pointer event
                # keeps the main loop active so guest time tracks wall time and
                # the recovery timestamp is meaningful.
                kick += 1
                q.cmd("input-send-event", events=[
                    {"type": "rel", "data": {"axis": "x", "value": 1 if kick & 1 else -1}},
                    {"type": "rel", "data": {"axis": "y", "value": 0}},
                ])
                tail = capture.bytes()[len(before):]
                if b"recovery OK" in tail or b"recovery FAILED" in tail:
                    break
                time.sleep(0.05)
            result["recovery_seconds"] = round(time.time() - t0, 2)
            result["recovery_ok"] = b"recovery OK" in tail
            if not result["recovery_ok"]:
                print("GPU recovery did not report OK", file=sys.stderr)

        if args.selftest:
            q.cmd("send-key", keys=[{"type": "qcode", "data": "f10"}])

        if args.mouse:
            # Small back-and-forth motion so every 16ms frame has damage.
            start = time.time()
            step = 0
            while time.time() - start < args.seconds:
                phase = (step // 40) % 2
                dx, dy = (5, 2) if phase == 0 else (-5, -2)
                q.cmd("input-send-event", events=[
                    {"type": "rel", "data": {"axis": "x", "value": dx}},
                    {"type": "rel", "data": {"axis": "y", "value": dy}},
                ])
                step += 1
                time.sleep(1.0 / 60.0)
        else:
            # Keep QEMU's main loop awake so guest time advances at wall-clock
            # speed even when the desktop itself is idle.
            start = time.time()
            kick = 0
            while time.time() - start < args.seconds:
                kick += 1
                q.cmd("input-send-event", events=[
                    {"type": "rel", "data": {"axis": "x", "value": 1 if kick & 1 else -1}},
                    {"type": "rel", "data": {"axis": "y", "value": 0}},
                ])
                time.sleep(0.1)
        q.cmd("quit")
    finally:
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
        capture.stop()

    # QEMU's file-backed serial output is buffered on Windows; parse only after
    # the process exits so the complete selftest/FPS log is visible.
    text = SERIAL.read_text(errors="replace") if SERIAL.exists() else ""
    if args.selftest:
        result["selftest"] = (
            "ZR soft selftest: PASS (0 failures)" in text or
            ("selftest 1 clear" in text and
             "selftest 2 solid" in text and
             "selftest 3 quad" in text and
             "selftest 4 scissor" in text and
             "selftest 5 cleanup delta=0" in text)
        )
        if not result["selftest"]:
            print("F10 selftest did not pass", file=sys.stderr)

    for line in text.splitlines():
        if "ZR PERF:" in line:
            try:
                result["fps"].append(int(line.split(":", 1)[1].split()[0]))
            except (IndexError, ValueError):
                pass
        if "ZR stats" in line and "errors=" in line:
            try:
                result["errors"] = max(
                    result["errors"],
                    int(line.rsplit("errors=", 1)[1].split()[0]))
            except (IndexError, ValueError):
                pass
        if "ZR stats" in line and "fences=" in line:
            try:
                part = line.rsplit("fences=", 1)[1].split()[0]
                ok, bad = part.split("/")
                result["fences_ok"] = max(result["fences_ok"], int(ok))
                result["fences_bad"] = max(result["fences_bad"], int(bad))
            except (IndexError, ValueError):
                pass
        if "ZR stats" in line and "timeouts=" in line:
            try:
                result["timeouts"] = max(
                    result["timeouts"],
                    int(line.rsplit("timeouts=", 1)[1].split()[0]))
            except (IndexError, ValueError):
                pass
        if "ZR stats" in line and "recover=" in line:
            try:
                part = line.rsplit("recover=", 1)[1].split()[0]
                ok, bad = part.split("/")
                result["recover_ok"] = max(result["recover_ok"], int(ok))
                result["recover_fail"] = max(result["recover_fail"], int(bad))
            except (IndexError, ValueError):
                pass
        if "ZR stats" in line and "pipe=" in line:
            try:
                part = line.rsplit("pipe=", 1)[1].split()[0]
                sub, waits, fast = part.split("/")
                result["pipe_submits"] = max(result["pipe_submits"], int(sub))
                result["pipe_waits"] = max(result["pipe_waits"], int(waits))
                result["pipe_fast"] = max(result["pipe_fast"], int(fast))
            except (IndexError, ValueError):
                pass
        if "ZR frame:" in line:
            try:
                work = line.split("work ", 1)[1].split(" us", 1)[0]
                gaps = line.split("interval ", 1)[1].split(" ms", 1)[0]
                w = [int(x.split("=", 1)[1]) for x in work.split()]
                g = [int(x.split("=", 1)[1]) for x in gaps.split()]
                result["frame_work_p50_us"] = max(result["frame_work_p50_us"], w[0])
                result["frame_work_p99_us"] = max(result["frame_work_p99_us"], w[1])
                result["frame_work_max_us"] = max(result["frame_work_max_us"], w[2])
                result["frame_interval_p50_ms"] = max(result["frame_interval_p50_ms"], g[0])
                result["frame_interval_p99_ms"] = max(result["frame_interval_p99_ms"], g[1])
                result["frame_interval_max_ms"] = max(result["frame_interval_max_ms"], g[2])
            except (IndexError, ValueError):
                pass
        if "ZR stats" in line and "cmds=" in line:
            result["frames"] += 1

    result["ok"] = bool(result["fps"])
    result["median_fps"] = (
        statistics.median(result["fps"]) if result["fps"] else 0)
    result["min_fps"] = min(result["fps"]) if result["fps"] else 0
    result["max_fps"] = max(result["fps"]) if result["fps"] else 0

    print(f"fps samples : {len(result['fps'])}")
    print(f"fps median  : {result['median_fps']}")
    print(f"fps min/max : {result['min_fps']} / {result['max_fps']}")
    print(f"gpu errors  : {result['errors']}")
    print(f"fences      : {result['fences_ok']} ok / {result['fences_bad']} bad")
    print(f"timeouts    : {result['timeouts']}")
    print(f"recoveries  : {result['recover_ok']} ok / {result['recover_fail']} fail")
    print(f"pipeline    : {result['pipe_submits']} submits, "
          f"{result['pipe_waits']} blocked / {result['pipe_fast']} already done")
    print(f"frame work  : p50={result['frame_work_p50_us']}us "
          f"p99={result['frame_work_p99_us']}us max={result['frame_work_max_us']}us")
    print(f"frame gap   : p50={result['frame_interval_p50_ms']}ms "
          f"p99={result['frame_interval_p99_ms']}ms max={result['frame_interval_max_ms']}ms")
    if args.inject:
        print(f"fault test  : mode {args.inject}, "
              f"{'PASS' if result['recovery_ok'] else 'FAIL'} "
              f"in {result['recovery_seconds']}s")
    if args.selftest:
        print(f"F10 selftest: {'PASS' if result['selftest'] else 'FAIL'}")
    print(f"serial log  : {SERIAL}")

    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(result, indent=2) + "\n")
        print(f"json        : {args.json}")

    return 0 if (result["ok"] and
                 (not args.selftest or result["selftest"]) and
                 (not args.inject or result["recovery_ok"])) else 1


if __name__ == "__main__":
    raise SystemExit(main())
