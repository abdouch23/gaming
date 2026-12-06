#!/usr/bin/env python3
"""Static regression checks for ZarqaaOS USB 3.x/xHCI support.

These checks validate source-level contracts only. They do not prove that a
particular xHCI controller or USB device works on physical hardware.
"""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]

def read(rel: str) -> str:
    path = ROOT / rel
    if not path.is_file():
        raise SystemExit(f"FAIL: missing required source file: {rel}")
    return path.read_text(encoding="utf-8", errors="replace")

xhci = read("drivers/usb/xhci.c")
handoff = read("drivers/usb_handoff.c")
usb_core = read("drivers/usb/usb_core.c")
makefile = read("Makefile")
hid_report = read("include/drivers/usb/hid_report.h")
hid_vectors = read("tools/hid_test_vectors.h")
hid_wasm_test = read("tools/test_hid_report_wasm.c")

checks = {
    "xHCI driver matches PCI class/subclass/prog-if": (
        '.match_type = DRIVER_MATCH_CLASS_PROGIF' in xhci
        and '.class_code = 0x0C' in xhci
        and '.subclass = 0x03' in xhci
        and '.prog_if = 0x30' in xhci
    ),
    "multiple xHCI devices cannot overwrite global ring state": (
        "static bool xhci_probe_attempted" in xhci
        and "Additional xHCI controller skipped" in xhci
    ),
    "bounded xHCI extended-capability traversal": (
        "static bool xhci_bios_handoff" in xhci
        and "XHCI_MAX_EXT_CAPS" in xhci
        and "refusing unsafe takeover" in xhci
    ),
    "legacy fallback never touches xHCI controllers": (
        "xhci_handoff(" not in handoff
        and "if (dev->prog_if == 0x30) return false;" in handoff
    ),
    "Supported Protocol PSI tables are parsed": (
        "xhci_parse_supported_protocols" in xhci
        and "port_speed_has_psi" in xhci
        and "xhci_usb2_speed_from_psi" in xhci
    ),
    "PSI port ranges are clamped without 8-bit wraparound": (
        "uint16_t last_port" in xhci
        and "if (last_port > num_ports) last_port = num_ports;" in xhci
    ),
    "unknown controller-defined speed IDs are rejected": (
        "if (port_has_supported_protocol[port]) return 0;" in xhci
        and "major == 3u && minor == 0u" in xhci
    ),
    "PSI rate uses only the defined 8-bit mantissa": (
        "(psi >> 16) & 0xFFu" in xhci
    ),
    "USB2 reset and SuperSpeed warm reset are separate": (
        "PORTSC_WPR" in xhci and "PORTSC_WRC" in xhci
        and "PORTSC_PR" in xhci and "PORTSC_PRC" in xhci
    ),
    "SuperSpeed Endpoint Companion descriptor is parsed": (
        "USB_SS_EP_COMP_DESC" in xhci
        and "cand[cur].max_burst = p[next + 2u] & 0x0Fu" in xhci
        and "cand[cur].max_esit" in xhci
    ),
    "endpoint context uses Max Burst and Max ESIT Payload": (
        "((uint32_t)(maxburst & 0xFF) << 8)" in xhci
        and "(((uint32_t)max_esit & 0xFFFFu) << 16)" in xhci
    ),
    "periodic high/super-speed payload limits are checked": (
        "cand[cur].max_esit > 3072u" in xhci
    ),
    "scratchpad Hi/Lo fields use the specified ordering": (
        "(((hcsparams2 >> 27) & 0x1Fu) << 5)" in xhci
        and "((hcsparams2 >> 21) & 0x1Fu)" in xhci
    ),
    "scratchpad pointer array supports multiple low-32-bit pages": (
        "pmm_alloc_blocks_low32(arr_pages)" in xhci
        and "arr_pages * PAGE_SIZE" in xhci
    ),
    "DMA resources are retained if Disable Slot fails": (
        "Disable Slot failed" in xhci
        and "DMA pages retained safely" in xhci
        and "release_device_dma(d);" in xhci
    ),
    "HID reports use actual transfer length": (
        "h->len - residual" in xhci
        and "hid_report(d, h, actual)" in xhci
    ),
    "mouse report descriptors are parsed before any boot fallback": (
        "hid_parse_report_desc(d->data, rl, &h->ptr)" in xhci
        and "parsed = h->ptr.x.valid && h->ptr.y.valid" in xhci
        and "h->type = HID_POINTER;" in xhci
        and "mouse descriptor unavailable; using boot layout" in xhci
    ),
    "HID parser supports report IDs and 16-bit axes": (
        "off_by_id[rid] = 8" in hid_report
        and "hid_get_bits" in hid_report
        and "rid" in hid_report and "uint8_t rid" in hid_report
    ),
    "YICHIP 16-bit report-ID descriptor vector is tested": (
        "yichip_mouse" in hid_vectors
        and "0x16, 0x01, 0xF8" in hid_vectors
        and "hid_parse_report_desc(yichip_mouse" in hid_wasm_test
    ),
    "USB core reports implemented scope honestly": (
        "HID keyboard and pointer devices" in usb_core
        and "External hubs and non-HID USB classes are not implemented yet" in usb_core
    ),
    "USB source checks are part of make check": (
        "python3 tools/verify_usb.py" in makefile
    ),
    "QEMU profile exposes a qemu-xhci controller": (
        "-device qemu-xhci,id=xhci" in makefile
    ),
}

failed = 0
for name, ok in checks.items():
    print(f"{'PASS' if ok else 'FAIL'}: {name}")
    failed += not ok

if failed:
    print(f"USB source verification failed: {failed}/{len(checks)} checks", file=sys.stderr)
    raise SystemExit(1)

print(f"USB source verification passed: {len(checks)}/{len(checks)} checks")
print("NOTE: Static checks are not a substitute for xHCI device-transfer tests in QEMU or on hardware.")
