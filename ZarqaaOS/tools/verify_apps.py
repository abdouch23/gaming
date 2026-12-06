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
launcher = read("desktop/applications/launchpad_app.c")
makefile = read("Makefile")

# Every launchpad item must have a stable ID and a dispatcher route.
launchpad_ids = set(re.findall(r"\{\s*(APP_[A-Z0-9_]+)\s*,", launcher))
dispatch_ids = set(re.findall(r"case\s+(APP_[A-Z0-9_]+)\s*:", desktop))
for app_id in sorted(launchpad_ids):
    if not re.search(rf"#define\s+{re.escape(app_id)}\s+\d+", header):
        fail(f"{app_id} is listed but has no numeric definition")
    if app_id != "APP_SNAKE" and app_id not in dispatch_ids:
        fail(f"{app_id} is listed in Launchpad but has no desktop dispatcher case")

# App-open callbacks must return a window; dispatch uses one common function type.
required_sources = {
    "terminal_open": "desktop/applications/terminal.c",
    "file_manager_open": "desktop/applications/file_manager.c",
    "text_editor_open": "desktop/applications/text_editor.c",
    "task_manager_open": "desktop/applications/task_manager.c",
    "settings_open": "desktop/applications/settings.c",
    "wifi_manager_open": "desktop/applications/wifi_manager.c",
    "calculator_open": "desktop/applications/calculator.c",
    "browser_core_open": "desktop/applications/browser/core/window.c",
    "html_viewer_open": "desktop/applications/html_viewer.c",
    "quantum_viewer_open": "desktop/applications/quantum_viewer.c",
    "search_app_open": "desktop/applications/search_app.c",
    "debug_console_open": "desktop/applications/debug_console.c",
    "boot_logger_open": "desktop/applications/boot_logger.c",
    "device_manager_open": "desktop/applications/device_manager.c",
    "image_viewer_open": "desktop/applications/image_viewer.c",
    "benchmark_open": "desktop/applications/benchmark.c",
    "clock_app_open": "desktop/applications/clock_app.c",
    "word_open": "desktop/applications/word.c",
    "calendar_open": "desktop/applications/calendar_app.c",
    "sysinfo_open": "desktop/applications/sysinfo_app.c",
    "game2048_open": "desktop/applications/game2048.c",
    "minesweeper_open": "desktop/applications/minesweeper.c",
    "audio_player_open": "desktop/applications/audio_player.c",
    "video_player_open": "desktop/applications/audio_player.c",
    "launchpad_open": "desktop/applications/launchpad_app.c",
    "storage_detector_open": "desktop/applications/storage_detector_app.c",
    "power_menu_open": "desktop/applications/power_menu.c",
    "paint_open": "desktop/applications/paint.c",
    "python_ide_open": "desktop/applications/python_ide.c",
}
for symbol, source in required_sources.items():
    text = read(source)
    if not re.search(rf"struct\s+window\s*\*\s*{re.escape(symbol)}\s*\(", text):
        fail(f"{symbol} is not implemented with the common window-returning API in {source}")
    if source.startswith("desktop/applications/browser/core/"):
        built = "desktop/applications/browser/core/*.c" in makefile
    else:
        built = source in makefile
    if not built:
        fail(f"{source} exists but is not part of the production Makefile")
    if not re.search(rf"open_func\s*=\s*{re.escape(symbol)}\s*;", desktop):
        fail(f"{symbol} is implemented and built but is not dispatched")

# Snake is a process, not a GUI window; verify its process launch path separately.
if "process_exec(\"/hd0/snake.elf\", \"snake\")" not in desktop:
    fail("Snake does not launch its user ELF")
if "fat_root/snake.elf" not in makefile:
    fail("Snake ELF is not included in the user program targets")

# The vector browser's URL-open function is the file-association target.
if not re.search(r"struct\s+window\s*\*\s*browser_open_url\s*\(", read("desktop/applications/html_viewer.c")):
    fail("HTML file association does not resolve to a window-returning vector browser")
if not re.search(r"extern\s+struct\s+window\s*\*\s*browser_open_url", read("desktop/applications/file_manager.c")):
    fail("File Manager HTML association declaration is missing")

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
if "APP_WIFI" not in launcher or "Ethernet Manager" not in launcher or "Simulation only" in launcher:
    fail("APP_WIFI must be routed and labeled as the real Ethernet Manager")
if "networks[ns->connected_index]" in read("desktop/applications/wifi_manager.c"):
    fail("Ethernet Manager still indexes the removed Wi-Fi access-point list")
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
if "hda_start_ring" not in read("desktop/applications/audio_player.c") or "ac97_start_ring" not in read("desktop/applications/audio_player.c"):
    fail("Audio Player is not connected to the HDA/AC97 PCM output drivers")
main_src = read("kernel/main.c")
if main_src.find("driver_manager_init();") > main_src.find("audio_init();"):
    fail("Audio defaults are applied before HDA PCI probing has completed")
if "run-e1000" not in makefile or "run-hda" not in makefile:
    fail("QEMU E1000/HDA hardware validation profiles are missing")
for rel in ("THIRD_PARTY_NOTICES.md", "licenses/lwip-BSD-3-Clause.txt",
            "licenses/minimp3-Public-Domain.txt", "docs/DRIVERS_AUDIO_NETWORK_AR.md"):
    if not (ROOT / rel).is_file():
        fail(f"Open-source license or hardware-support documentation is missing: {rel}")
if len(re.findall(r"\{\s*(APP_[A-Z0-9_]+)\s*,", launcher)) != len(launchpad_ids):
    fail("Launchpad contains duplicate application IDs")
if "wifi_manager.c" not in makefile:
    fail("Network Lab simulator is not part of the production build")
search_src = read("desktop/applications/search_app.c")
search_ids = set(re.findall(r"\{\s*\"[^\"]*\"\s*,\s*(APP_[A-Z0-9_]+)\s*\}", search_src))
for searchable_id in (launchpad_ids - {"APP_SEARCH"}):
    if searchable_id not in search_ids:
        fail(f"Search app catalogue is missing {searchable_id}")
for searchable_id in ("APP_LAUNCHPAD", "APP_POWER"):
    if searchable_id not in search_ids:
        fail(f"Search app catalogue is missing {searchable_id}")
if "APP_BROWSER_PRO" in launcher or "APP_BROWSER_PRO" in read("desktop/applications/search_app.c"):
    fail("Stale Browser Pro ID reference remains")

# Launchpad has a visible route and paging support for the complete catalogue.
if '"App Hub"' not in desktop or "APP_LAUNCHPAD" not in desktop:
    fail("Launchpad has no visible entry point")
if "Page Down" not in launcher or "Page Up" not in launcher:
    fail("Launchpad catalogue paging is missing")

print(f"[APPS] PASS: {len(launchpad_ids)} Launchpad IDs are registered and routed")
print(f"[APPS] PASS: {len(required_sources)} window applications are built and dispatched")
print("[APPS] PASS: Snake process launch, browser file association, and Launchpad paging")
print("[APPS] PASS: wired PCI Ethernet (E1000/RTL8168/RTL8139), lwIP DHCP, and real link-state contracts")
print("[APPS] PASS: AC97/HDA PCM wiring, low-32-bit DMA, post-probe audio init, and QEMU hardware profiles")
print("[APPS] INFO: no 802.11 Wi-Fi chipset driver is included; compositor demo and Browser Pro C++ prototype remain intentionally disabled")
