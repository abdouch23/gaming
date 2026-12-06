#!/usr/bin/env python3
"""Builds and runs the host ztext harness (metrics + clip/blend checks)."""
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))


def main():
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        print("SKIP verify_ztext: no host C compiler")
        return 0
    for p in ("gui/ztext.c", "include/gui/ztext.h", "include/gui/ztext_fonts.h",
              "gui/fonts/Inter-OFL-LICENSE.txt"):
        if not os.path.exists(os.path.join(ROOT, p)):
            print("FAIL: missing", p)
            return 1
    exe = os.path.join(tempfile.mkdtemp(), "ztext_harness")
    cmd = [cc, "-std=c11", "-O1", "-Wall", "-Wextra", "-fsanitize=address,undefined",
           "-I" + os.path.join(ROOT, "include"), "-o", exe,
           os.path.join(ROOT, "gui/ztext.c"),
           os.path.join(ROOT, "tools/ztext_bake/ztext_harness.c")]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        # sanitizers may be unavailable; retry plain
        cmd.remove("-fsanitize=address,undefined")
        r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout + r.stderr)
        print("FAIL: harness build")
        return 1
    r = subprocess.run([exe], capture_output=True, text=True)
    print(r.stdout.strip())
    if r.returncode:
        print(r.stderr)
        print("FAIL: ztext harness")
        return 1
    print("verify_ztext: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
