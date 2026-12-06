#!/usr/bin/env python3
"""Boot the scheduler self-test build under QEMU and report PASS/FAIL lines.

Build first:  make ZARQAA_EXTRA_CFLAGS=-DZARQAA_SCHED_SELFTEST build/zarqaaos.iso LIMINE_TOOL=true
Usage: tools/run_selftest.py [--smp N ...] [--timeout S]
Exit status 1 if any [SELFTEST] FAIL line (or no DONE line) is seen.
"""
import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import qemu_shot  # noqa: E402


def run(smp, timeout, out_dir):
    serial = os.path.join(out_dir, f"selftest-smp{smp}.log")
    open(serial, "w").close()
    qemu, sock, lock = qemu_shot.start_qemu(serial, smp)
    done = False
    try:
        end = time.time() + timeout
        while time.time() < end and qemu.poll() is None:
            time.sleep(1)
            if "[SELFTEST] DONE" in open(serial, errors="replace").read():
                done = True
                break
    finally:
        qemu_shot.stop_qemu(qemu, lock)
    lines = [l.strip() for l in open(serial, errors="replace") if "[SELFTEST]" in l]
    return done, lines


def main():
    args, smps, timeout, out = sys.argv[1:], [], 240.0, "/tmp"
    while args:
        a = args.pop(0)
        if a == "--smp":
            smps.append(int(args.pop(0)))
        elif a == "--timeout":
            timeout = float(args.pop(0))
        elif a == "--out":
            out = args.pop(0)
    rc = 0
    for smp in smps or [1, 2, 4]:
        done, lines = run(smp, timeout, out)
        print(f"===== -smp {smp} =====")
        print("\n".join(lines))
        if not done or any(" FAIL " in l for l in lines):
            rc = 1
            print(f"-smp {smp}: FAILED" + ("" if done else " (no DONE line: crash or timeout)"))
    return rc


if __name__ == "__main__":
    sys.exit(main())
