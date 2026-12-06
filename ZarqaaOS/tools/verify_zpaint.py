#!/usr/bin/env python3
"""Verify the zpaint vector library and zicons icon set.

Static checks (always run): app ids mirrored in gui/zicons.c match
include/desktop/desktop.h, every Launchpad app has an icon and gradient,
the sources are wired into the Makefile and kernel-safe (no libm).
Dynamic checks: builds gui/zpaint.c + gui/zicons.c with the host compiler
together with tools/zpaint_host/main.c and runs the pixel assertions.
SKIP (exit 0) for the dynamic part when no host C compiler exists.
"""
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def fail(msg):
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def static_checks():
    zicons = (ROOT / "gui/zicons.c").read_text()
    desktop = (ROOT / "include/desktop/desktop.h").read_text()
    launchpad = (ROOT / "desktop/applications/launchpad_app.c").read_text()
    makefile = (ROOT / "Makefile").read_text()

    real = dict(re.findall(r"#define\s+(APP_[A-Z0-9_]+)\s+(\d+)", desktop))
    mirror = dict(re.findall(r"#define\s+(APP_[A-Z0-9_]+)\s+(\d+)", zicons))
    if not mirror:
        fail("gui/zicons.c has no host APP_* mirror block")
    for name, value in mirror.items():
        if real.get(name) != value:
            fail(f"{name} mirror ({value}) differs from desktop.h ({real.get(name)})")

    table = zicons.split("static const zicons_app_t APPS[]")[1].split("};")[0]
    mapped = set(re.findall(r"\{\s*(APP_[A-Z0-9_]+)\s*,", table))
    registry = set(re.findall(r"\{\s*(APP_[A-Z0-9_]+)\s*,\s*\"", launchpad))
    if len(registry) < 20:
        fail("could not parse the Launchpad app registry")
    missing = sorted((registry | {"APP_LAUNCHPAD"}) - mapped)
    if missing:
        fail("apps without a zicons tile: " + ", ".join(missing))
    unknown = sorted(mapped - set(real))
    if unknown:
        fail("zicons maps unknown apps: " + ", ".join(unknown))

    for needle in ("gui/zpaint.c", "gui/zicons.c"):
        if needle not in makefile:
            fail(f"{needle} is not in the Makefile C_SOURCES")
    if "python3 tools/verify_zpaint.py" not in makefile:
        fail("verify_zpaint.py is not wired into make check")
    for f in ("gui/zpaint.c", "gui/zicons.c"):
        text = re.sub(r"/\*.*?\*/|//[^\n]*", "", (ROOT / f).read_text(), flags=re.S)
        if re.search(r"#include\s*<math\.h>|\b(sinf|cosf|atan2f|sqrtf|powf|floorf|ceilf)\s*\(", text):
            fail(f"{f} uses libm")
    print(f"PASS: zicons covers {len(mapped)} apps and matches desktop.h ids")


def dynamic_checks():
    cc = next((c for c in (shutil.which("cc"), shutil.which("gcc"), shutil.which("clang")) if c), None)
    if not cc:
        print("SKIP: no host C compiler for the zpaint harness")
        return
    with tempfile.TemporaryDirectory() as tmp:
        exe = Path(tmp) / "zpaint_host"
        build = subprocess.run(
            [cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror", "-DZP_HOST",
             f"-I{ROOT / 'include'}", str(ROOT / "gui/zpaint.c"), str(ROOT / "gui/zicons.c"),
             str(ROOT / "tools/zpaint_host/main.c"), "-lm", "-o", str(exe)],
            capture_output=True, text=True)
        if build.returncode:
            fail("host build failed:\n" + build.stderr)
        run = subprocess.run([str(exe), "test"], capture_output=True, text=True, timeout=120)
        sys.stdout.write(run.stdout)
        if run.returncode:
            fail("zpaint pixel assertions failed")
    print("PASS: zpaint pixel assertions (coverage, hairline, clip, gradients, paths, effects, tiles)")


static_checks()
dynamic_checks()
