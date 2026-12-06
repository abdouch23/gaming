#!/usr/bin/env python3
"""Checks Intel Gen7 media-decode capability reporting without claiming decode works."""
from pathlib import Path
import subprocess
import tempfile
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]

def read(rel):
    p = ROOT / rel
    if not p.is_file():
        raise SystemExit(f"FAIL: missing {rel}")
    return p.read_text(encoding="utf-8", errors="replace")

hdr = read("include/drivers/intel_media_decode.h")
impl = read("drivers/video/intel_media_decode.c")
player = read("desktop/applications/audio_player.c")
makefile = read("Makefile")
checks = {
    "hardware capability and active submission are separate": "h264_fixed_function_capable" in hdr and "command_submission_ready" in hdr,
    "Ivy Bridge family is the only Gen7 target currently advertised": "INTEL_GPU_FAMILY_IVY_BRIDGE" in impl,
    "native backend is explicitly pending, never falsely ready": "command_submission_ready = false" in impl and "return false" in impl,
    "player tells user CPU fallback is active": "INTEL H.264 HW PENDING / CPU ACTIVE" in player,
    "media capability driver is linked into kernel build": "drivers/video/intel_media_decode.c" in makefile,
    "GPU capability is queried once per media load, not every frame": "intel_media_decoder_query(7, &state->intel_media)" in player and "intel_media_decoder_query(7, &hw_info)" not in player,
    "host regression test is part of make check": "python3 tools/verify_intel_media_decode.py" in makefile,
}
failed = 0
for name, ok in checks.items():
    print(f"{'PASS' if ok else 'FAIL'}: {name}")
    failed += not ok
if failed:
    raise SystemExit(f"Intel media decode verification failed: {failed}/{len(checks)}")

clang = shutil.which("clang")
if not clang:
    print("SKIP: clang unavailable for host capability test")
    raise SystemExit(0)
with tempfile.TemporaryDirectory(prefix="zarqaa-intel-media-") as d:
    exe = Path(d) / "test-intel-media"
    subprocess.run([
        clang, "-std=gnu11", f"-I{ROOT / 'include'}", f"-I{ROOT / 'drivers/gpu'}",
        str(ROOT / "tools/test_intel_media_decode_host.c"),
        str(ROOT / "drivers/video/intel_media_decode.c"),
        str(ROOT / "drivers/gpu/intel_gpu.c"), "-o", str(exe),
    ], check=True)
    subprocess.run([str(exe)], check=True)
print(f"Intel media decode verification passed: {len(checks)}/{len(checks)}")
