#!/usr/bin/env python3
"""Run the unmodified Intel GMA driver against the virtual HD 4400 card.

Builds drivers/gpu/intel_gma.c for the host together with
tools/intel_gma_sim/virtual_hd4400.c and runs every scenario. Linux x86-64 only
(the card model traps MMIO stores with SIGSEGV and decodes them).
"""
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SIM = ROOT / "tools" / "intel_gma_sim"

if platform.system() != "Linux" or platform.machine() not in ("x86_64", "AMD64"):
    print("SKIP: virtual HD 4400 needs a Linux x86-64 host")
    sys.exit(0)
cc = next((c for c in (shutil.which("cc"), shutil.which("gcc"), shutil.which("clang")) if c), None)
if not cc:
    print("SKIP: no host C compiler for the virtual HD 4400")
    sys.exit(0)

with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / "virtual_hd4400"
    subprocess.run([
        cc, "-std=gnu11", "-O2", "-Wall", "-Wextra", "-Werror",
        f"-I{ROOT / 'include'}", f"-I{ROOT / 'drivers/gpu'}",
        "-include", str(SIM / "sim_prelude.h"),
        str(SIM / "virtual_hd4400.c"),
        str(ROOT / "drivers/gpu/intel_gma.c"),
        str(ROOT / "drivers/gpu/intel_gpu.c"),
        "-o", str(exe),
    ], check=True)
    sys.exit(subprocess.run([str(exe)], timeout=300).returncode)
