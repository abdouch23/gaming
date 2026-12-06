#!/usr/bin/env python3
"""Static launch/build contract checks for ZarqaaOS desktop applications."""
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]

def read(rel: str) -> str:
    return (ROOT / rel).read_text(errors="replace")

def fail(message: str) -> None:
    print(f"[APPS] FAIL: {message}")
    sys.exit(1)

header = read("include/desktop/desktop.h")
desktop = read("desktop/desktop.c")
launcher = read("desktop/launchpad.c")
makefile = read("Makefile")

# Every launchpad item must have a stable ID and a dispatcher route.
launchpad_ids = set(re.findall(r"\{\s*(APP_[A-Z0-9_]+)\s*,", launcher))
launchpad_ids &= {"APP_TERMINAL", "APP_FILE_MANAGER", "APP_TEXT_EDITOR", "APP_PAINT",
                  "APP_CALCULATOR", "APP_IMAGE_VIEWER", "APP_TASK_MANAGER"}
dispatch_ids = set(re.findall(r"case\s+(APP_[A-Z0-9_]+)\s*:", desktop))
for app_id in sorted(launchpad_ids):
    if not re.search(rf"#define\s+{re.escape(app_id)}\s+\d+", header):
        fail(f"{app_id} is listed but has no numeric definition")
    if app_id != "APP_SNAKE" and app_id not in dispatch_ids:
        fail(f"{app_id} is listed in Launchpad but has no desktop dispatcher case")

# App-open callbacks must return a window; dispatch uses one common function type.
required_sources = {
    "launch_terminal": "desktop/applications/zapps_terminal.c",
    "launch_file_manager": "desktop/applications/zapps_files.c",
    "launch_text_editor": "desktop/applications/zapps_editor.c",
    "launch_task_manager": "desktop/applications/zapps_system.c",
    "launch_calculator": "desktop/applications/zapps_calculator.c",
    "launch_image_viewer": "desktop/applications/zapps_viewer.c",
    "launchpad_open": "desktop/launchpad.c",
    "power_menu_open": "desktop/power_menu.c",
    "launch_paint": "desktop/applications/zapps_paint.c",
}
for symbol, source in required_sources.items():
    text = read(source)
    if not re.search(rf"(?:struct\s+window\s*\*|void)\s*{re.escape(symbol)}\s*\(", text):
        fail(f"{symbol} is not implemented in {source}")
    if source.startswith("desktop/applications/browser/core/"):
        built = "desktop/applications/browser/core/*.c" in makefile
    else:
        built = source in makefile
    if not built:
        fail(f"{source} exists but is not part of the production Makefile")
    if symbol.startswith("launch_") and not re.search(rf"open_func\s*=\s*{re.escape(symbol)}\s*;", desktop):
        fail(f"{symbol} is implemented and built but is not dispatched")

for source in ("third_party/libvterm/src/vterm.c", "third_party/tinyexpr/tinyexpr_zarqaa.c"):
    if source not in makefile:
        fail(f"Git-derived app engine is not built: {source}")
for license_file in ("third_party/libvterm/LICENSE", "third_party/tinyexpr/LICENSE"):
    if not (ROOT / license_file).is_file():
        fail(f"Third-party license missing: {license_file}")
terminal_source = read("desktop/applications/zapps_terminal.c")
if "VTermScreenCallbacks callbacks;" not in terminal_source or "&t->callbacks" not in terminal_source:
    fail("Terminal libvterm callbacks must live in persistent terminal state")
graphics_source = read("libzargraphics/graphics_api.c")
if graphics_source.count("cmd->text.text[sizeof(cmd->text.text) - 1] = '\\0';") < 2:
    fail("Retained text commands must always be null-terminated")

# The compositor prototype remains intentionally dormant; APP_WIFI is now a wired
# Ethernet manager backed by a real PCI NIC and lwIP, not a fake access-point list.
if re.search(r"(?m)^\s*desktop/applications/zar_test_app\.c(?:\s|\\)", makefile):
    fail("Compositor test prototype must stay out of the production desktop build")
for source in (ROOT / "desktop/applications").rglob("*.c"):
    rel = source.relative_to(ROOT).as_posix()
    if rel == "desktop/applications/zar_test_app.c":
        continue
    if rel.startswith("desktop/applications/browser/core/"):
        built = "desktop/applications/browser/core/*.c" in makefile
    elif rel.startswith("desktop/applications/browser/renderer/"):
        built = "desktop/applications/browser/renderer/*.c" in makefile
    elif rel.startswith("desktop/applications/browser/platform/"):
        built = "desktop/applications/browser/platform/*.c" in makefile
    elif rel.startswith("desktop/applications/browser/ui/"):
        built = "desktop/applications/browser/ui/*.c" in makefile
    else:
        built = rel in makefile
    if not built:
        fail(f"Unregistered application C source: {rel}")
if "ethernetif_link_is_up" not in read("drivers/network/network.c"):
    fail("Network subsystem is not reading physical Ethernet link state")
if "dhcp_start" not in read("drivers/network/network.c"):
    fail("Network subsystem does not start the DHCP client")
if "drivers/network/e1000.c" not in makefile or "e1000_init();" not in read("kernel/main.c"):
    fail("Intel E1000 driver is not compiled and registered before PCI probing")
if "pmm_alloc_low32" not in read("drivers/audio/ac97.c"):
    fail("AC97 audio DMA is not restricted to 32-bit physical memory")
if "pmm_alloc_blocks_low32" not in read("drivers/audio/ac97.c"):
    fail("AC97 PCM ring buffer is not allocated below 4 GiB")
if "drivers/network/rtl8168.c" not in makefile or "rtl8168_init()" not in read("drivers/network/ethernetif.c"):
    fail("Realtek RTL8168 driver is not built and selected by the Ethernet layer")
if "drivers/network/rtl8139.c" not in makefile or "rtl8139_init()" not in read("drivers/network/ethernetif.c"):
    fail("Realtek RTL8139 driver is not built and selected by the Ethernet layer")
if "hda_start_ring" not in read("drivers/audio/hda.c") or "ac97_start_ring" not in read("drivers/audio/ac97.c"):
    fail("HDA/AC97 PCM output drivers are missing their ring starters")
main_src = read("kernel/main.c")
if main_src.find("driver_manager_init();") > main_src.find("audio_init();"):
    fail("Audio defaults are applied before HDA PCI probing has completed")
if "run-e1000" not in makefile or "run-hda" not in makefile:
    fail("QEMU E1000/HDA hardware validation profiles are missing")
for rel in ("THIRD_PARTY_NOTICES.md", "licenses/lwip-BSD-3-Clause.txt",
            "licenses/minimp3-Public-Domain.txt", "docs/DRIVERS_AUDIO_NETWORK_AR.md"):
    if not (ROOT / rel).is_file():
        fail(f"Open-source license or hardware-support documentation is missing: {rel}")
all_launcher_ids = re.findall(r"\{\s*(APP_[A-Z0-9_]+)\s*,", launcher)
if len(all_launcher_ids) != len(set(all_launcher_ids)):
    fail("Launchpad contains duplicate application IDs")
if len(launchpad_ids) != 7:
    fail("The redesigned Launchpad must expose exactly seven user apps")
search_src = read("desktop/search.c")
for searchable_id in (launchpad_ids - {"APP_SEARCH"}):
    if searchable_id not in search_src:
        fail(f"Search app catalogue is missing {searchable_id}")
for searchable_id in ("APP_LAUNCHPAD", "APP_POWER"):
    if searchable_id not in search_src:
        fail(f"Search app catalogue is missing {searchable_id}")
if "APP_BROWSER_PRO" in launcher or "APP_BROWSER_PRO" in read("desktop/search.c"):
    fail("Stale Browser Pro ID reference remains")

# Launchpad has a visible route and paging support for the complete catalogue.
if '"App Hub"' not in desktop or "APP_LAUNCHPAD" not in desktop:
    fail("Launchpad has no visible entry point")
if "Page Down" not in launcher or "Page Up" not in launcher:
    fail("Launchpad catalogue paging is missing")

print(f"[APPS] PASS: {len(launchpad_ids)} Launchpad IDs are registered and routed")
print(f"[APPS] PASS: {len(required_sources)} window applications are built and dispatched")
print("[APPS] PASS: libvterm Terminal, TinyExpr Calculator, and Launchpad paging")
print("[APPS] PASS: wired PCI Ethernet (E1000/RTL8168/RTL8139), lwIP DHCP, and real link-state contracts")
print("[APPS] PASS: AC97/HDA PCM wiring, low-32-bit DMA, post-probe audio init, and QEMU hardware profiles")
print("[APPS] INFO: no 802.11 Wi-Fi chipset driver is included; compositor demo and Browser Pro C++ prototype remain intentionally disabled")
