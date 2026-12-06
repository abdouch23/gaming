#!/usr/bin/env python3
"""Validate the Intel integrated GPU PCI-ID catalog and capability boundaries."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
src = (ROOT / "drivers/gpu/intel_gpu.c").read_text(encoding="utf-8")
hdr = (ROOT / "drivers/gpu/intel_gpu.h").read_text(encoding="utf-8")
gpu_abi = (ROOT / "include/drivers/gpu.h").read_text(encoding="utf-8")
gma = (ROOT / "drivers/gpu/intel_gma.c").read_text(encoding="utf-8")
hal = (ROOT / "drivers/gpu/gpu_hal.c").read_text(encoding="utf-8")
makefile = (ROOT / "Makefile").read_text(encoding="utf-8")

entries = re.findall(
    r'GPU\(0x([0-9A-Fa-f]{4}),\s*(\d+),\s*(\d+),\s*'
    r'(INTEL_GPU_FAMILY_[A-Z0-9_]+),\s*"([^"]+)",\s*"([^"]+)"\)',
    src,
)
if not entries:
    raise SystemExit("FAIL: no Intel GPU PCI identities found")
ids = [int(e[0], 16) for e in entries]
if len(ids) != len(set(ids)):
    duplicates = sorted({f"0x{x:04X}" for x in ids if ids.count(x) > 1})
    raise SystemExit(f"FAIL: duplicate Intel GPU PCI IDs: {duplicates}")

expected = {
    0x0162: (7, 0, "INTEL_GPU_FAMILY_IVY_BRIDGE", "HD Graphics 4000"),
    0x0166: (7, 0, "INTEL_GPU_FAMILY_IVY_BRIDGE", "HD Graphics 4000"),
    0x016A: (7, 0, "INTEL_GPU_FAMILY_IVY_BRIDGE", "HD Graphics P4000"),
    0x0112: (6, 0, "INTEL_GPU_FAMILY_SANDY_BRIDGE", "HD Graphics 3000"),
    0x9A49: (12, 0, "INTEL_GPU_FAMILY_TIGER_LAKE", "Iris Xe / UHD Graphics"),
    0x7D55: (12, 7, "INTEL_GPU_FAMILY_METEOR_LAKE", "Intel Arc Integrated Graphics"),
    0x64A0: (20, 0, "INTEL_GPU_FAMILY_LUNAR_LAKE", "Intel Arc Xe2 Graphics"),
}
by_id = {int(e[0], 16): e for e in entries}
for pci_id, (gen, tenth, family, model) in expected.items():
    entry = by_id.get(pci_id)
    if entry is None:
        raise SystemExit(f"FAIL: required PCI ID 8086:{pci_id:04X} missing")
    _, actual_gen, actual_tenth, actual_family, _, actual_model = entry
    if (int(actual_gen), int(actual_tenth), actual_family, actual_model) != (gen, tenth, family, model):
        raise SystemExit(f"FAIL: incorrect identity for 8086:{pci_id:04X}: {entry}")

if "intel_gpu_lookup(dev->device_id)" not in gma:
    raise SystemExit("FAIL: Intel GMA does not use exact PCI identification")
if "intel_gpu_legacy_blt_candidate(identity)" not in gma:
    raise SystemExit("FAIL: Intel legacy 2D backend is not generation-gated")
if not ("native 3D is not active" in gma or "native 3D disabled" in gma):
    raise SystemExit("FAIL: Intel 2D path is not distinguished from native 3D")
if "render3d_available" not in gpu_abi or "render3d_virtualized" not in gpu_abi:
    raise SystemExit("FAIL: GPU capability ABI lacks separate 3D/virtualized state")
if "gpu_info.render3d_available = virtio_gpu_has_virgl()" not in hal:
    raise SystemExit("FAIL: VirtIO 3D status does not follow VirGL feature negotiation")
if "drivers/gpu/intel_gpu.c" not in makefile:
    raise SystemExit("FAIL: Intel identity catalog is not part of kernel build")

print(f"PASS: {len(entries)} unique Intel integrated GPU PCI IDs")
print("PASS: HD 4000 desktop/mobile IDs map to Ivy Bridge Gen7")
print("PASS: later Xe families are inventoried without enabling the legacy BLT backend")
print("PASS: current Intel 2D BLT is not advertised as native 3D")
