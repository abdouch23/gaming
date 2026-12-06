#!/usr/bin/env python3
"""Static source invariants for the ZarqaaOS hardening patch.

This is not a substitute for a full kernel boot/runtime test. It checks a small
set of source-level contracts that are easy to regress.
"""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]

def read(rel: str) -> str:
    path = ROOT / rel
    if not path.is_file():
        raise AssertionError(f"missing file: {rel}")
    return path.read_text(encoding="utf-8", errors="replace")

def fail(message: str) -> None:
    print(f"FAIL: {message}")
    sys.exit(1)

try:
    ids_src = read("include/zarqaa/syscall_numbers.h")
    kernel_api = read("include/kernel/syscall.h")
    user_api = read("usr/include/zarqaa.h")
    syscall_src = read("kernel/syscall.c")
    scheduler_src = read("kernel/scheduler.c")
    vmm_src = read("kernel/vmm.c")
    vfs_src = read("filesystem/vfs.c")
    zr_src = read("drivers/gpu/virgl/zr.c")
    smp_src = read("kernel/smp.c")
    cpu_local_src = read("kernel/cpu_local.c")
    makefile = read("Makefile")
    intel_gpu_src = read("drivers/gpu/intel_gpu.c")
    intel_gpu_hdr = read("drivers/gpu/intel_gpu.h")
    intel_gma_src = read("drivers/gpu/intel_gma.c")
    virtio_gpu_src = read("drivers/gpu/virtio_gpu.c")
    gpu_hal_hdr = read("include/drivers/gpu.h")
    gpu_hal_src = read("drivers/gpu/gpu_hal.c")
except AssertionError as exc:
    fail(str(exc))

# All user/kernel syscall IDs must originate from one shared header.
ids = dict(re.findall(r"^\s*#define\s+(ZR_SYS_[A-Z0-9_]+)\s+(\d+)\s*$", ids_src, re.M))
expected = {
    "ZR_SYS_EXIT": "0", "ZR_SYS_READ": "1", "ZR_SYS_WRITE": "2",
    "ZR_SYS_OPEN": "3", "ZR_SYS_CLOSE": "4", "ZR_SYS_EXEC": "9",
    "ZR_SYS_YIELD": "10", "ZR_SYS_MMAP": "11", "ZR_SYS_POLLKEY": "12",
    "ZR_SYS_SLEEP": "13",
}
for name, value in expected.items():
    if ids.get(name) != value:
        fail(f"shared syscall ID mismatch: {name} expected {value}, got {ids.get(name)}")
for src_name, src in (("kernel", kernel_api), ("user", user_api)):
    if "zarqaa/syscall_numbers.h" not in src:
        fail(f"{src_name} syscall API does not include the shared ABI header")

# Security-sensitive system calls must validate/copy user memory before dereference.
for token in ("copy_from_user", "copy_to_user", "copy_user_string", "vmm_user_range_valid"):
    if token not in syscall_src:
        fail(f"missing syscall user-memory guard: {token}")

# Round-robin and deferred cleanup invariants.
if "selected task to the back" not in scheduler_src or "TASK_ZOMBIE" not in scheduler_src:
    fail("scheduler round-robin/zombie cleanup marker missing")
if "mapped_pages != pages" not in scheduler_src or "vmm_unmap_page" not in scheduler_src:
    fail("mmap rollback path missing")

# Offset writes must exist and be used by the syscall layer.
if "int vfs_write_at(" not in vfs_src or "vfs_write_at(" not in syscall_src:
    fail("offset-based VFS write path missing")

# 3D renderer must allocate and attach a real depth resource and enable 3D DSA.
for token in ("ZR_DEPTH_RES", "ZR_DEPTH_SURFACE_HANDLE", "ZR_PIPE_BIND_DEPTH_STENCIL", "ZR_DSA_3D_HANDLE"):
    if token not in zr_src:
        fail(f"ZR depth pipeline marker missing: {token}")
if "VIRGL_FORMAT_Z24X8_UNORM" not in read("drivers/gpu/virgl/virgl_hw.h"):
    fail("VirGL Z24X8 depth format definition missing")

# Unsafe SMP path must be opt-in only.
if "ZARQAA_ENABLE_EXPERIMENTAL_SMP" not in smp_src:
    fail("experimental SMP guard missing")
# Intel GPU IDs must be exact and separate from backend support claims.
for pci_id in ("0x0162", "0x0166", "0x016A", "0x0112", "0x9A49", "0x7D55", "0x64A0"):
    if f"GPU({pci_id}," not in intel_gpu_src:
        fail(f"Intel GPU catalog missing required PCI ID {pci_id}")
if "intel_gpu_lookup(dev->device_id)" not in intel_gma_src:
    fail("Intel GMA path still uses broad PCI-ID prefix guessing")
if "intel_gpu_legacy_blt_candidate(identity)" not in intel_gma_src:
    fail("Intel legacy BLT backend lacks generation gate")
if not ("native 3D is not active" in intel_gma_src or "native 3D disabled" in intel_gma_src):
    fail("Intel BLT backend does not clearly distinguish 2D from native 3D")
if "render3d_available" not in gpu_hal_hdr or "render3d_virtualized" not in gpu_hal_hdr:
    fail("GPU info does not expose separate 3D/virtualized capability flags")
if "gpu_info.render3d_available = virtio_gpu_has_virgl()" not in gpu_hal_src:
    fail("VirtIO 3D capability is not derived from negotiated VirGL support")
feature_read = "uint64_t device_features = virtio_read_device_features();"
version_guard = "if (!(device_features & (1ULL << VIRTIO_F_VERSION_1)))"
feature_read_pos = virtio_gpu_src.find(feature_read)
guard_start = virtio_gpu_src.find(version_guard)
if feature_read_pos < 0 or guard_start <= feature_read_pos:
    fail("VirtIO GPU does not reject devices missing mandatory VERSION_1")
feature_write = virtio_gpu_src.find("virtio_write_driver_features(driver_features);", guard_start)
guard_body = virtio_gpu_src[guard_start:feature_write]
if feature_write < 0 or "VIRTIO_STATUS_FAILED" not in guard_body or "return false;" not in guard_body:
    fail("VirtIO GPU continues initialization when VERSION_1 is missing")
if "driver_features |= (1ULL << VIRTIO_F_VERSION_1);" not in virtio_gpu_src[guard_start:feature_write]:
    fail("VirtIO GPU does not request the mandatory VERSION_1 feature")
present_start = intel_gma_src.find("bool intel_gma_present_rect(")
present_body = intel_gma_src[present_start:intel_gma_src.find("bool intel_gma_present_gtt(", present_start)]
if present_start < 0 or "dst_pitch != (uint32_t)gma_state.pitch" in present_body:
    fail("Intel present still rejects a backbuffer pitch that differs from the scanout stride")
if "src_pitch & 0xFFFFu" not in present_body:
    fail("Intel present does not program an independent BLT source pitch")
for token, why in (
    ("plane_cntr & (1u << 10)", "tiled scanout is not rejected before linear BLT writes"),
    ("& 0xFFFFF000u", "DSPxSURF flag bits are not masked from the GTT offset"),
    ("plane_base[plane] + 0x08", "active plane stride register is not read"),
    ("gtt_ranges_overlap(", "firmware scanout overlap with driver GTT ranges is not checked"),
    ("BLT ring did not accept programming", "BLT ring programming is not verified"),
):
    if token not in intel_gma_src:
        fail(f"Intel GMA: {why}")
if "drivers/gpu/intel_gpu.c" not in makefile:
    fail("Intel PCI GPU catalog is not part of kernel build")

if "fat_root" not in makefile:
    fail("Makefile does not prepare the FAT root staging directory")
if "duplicate CPU identifier" not in cpu_local_src or "out of memory" not in cpu_local_src:
    fail("per-CPU allocation/identity guards missing")
if "task_create_user disabled" not in scheduler_src or "process_create disabled" not in scheduler_src:
    fail("unsafe legacy Ring 3 entry-point APIs were not disabled")

print("PASS: ZarqaaOS source invariants")
print("NOTE: static checks only; full NASM/link/ISO/UEFI runtime tests are still required.")
