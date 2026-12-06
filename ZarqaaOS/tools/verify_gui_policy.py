#!/usr/bin/env python3
"""Regression checks for the centralized ZarqaaOS GUI interaction policy."""
from pathlib import Path
import sys
import subprocess
import tempfile
import struct

ROOT = Path(__file__).resolve().parents[1]

def read(name: str) -> str:
    path = ROOT / name
    if not path.is_file():
        raise AssertionError(f"missing: {name}")
    return path.read_text(encoding="utf-8", errors="replace")

try:
    policy = read("include/desktop/gui_policy.h")
    header = read("include/desktop/window_manager.h")
    wm = read("desktop/window_manager.c")
    desktop = read("desktop/desktop.c")
    zsr_header = read("include/gui/zml_smart_renderer.h")
    zsr = read("gui/zml_smart_renderer.c")
    makefile = read("Makefile")
    bat = read("BUILD_ISO.bat")
    compatibility_bat = read("make_iso.bat")
    burn_bat = read("BURN_USB.bat")
    iso_script = read("tools/build_iso.sh")
    boot_png_script = ROOT / "tools/make_boot_bg.py"

    required = [
        "GUI_TOP_BAR_HEIGHT", "GUI_TITLEBAR_HEIGHT", "GUI_WINDOW_MIN_WIDTH",
        "GUI_WINDOW_MIN_HEIGHT", "GUI_WINDOW_EDGE_MARGIN",
        "GUI_TITLE_MINIMIZE_OFFSET", "GUI_TITLE_CLOSE_OFFSET",
        "GUI_TITLE_MAXIMIZE_OFFSET", "GUI_TITLE_BUTTON_HALF_HIT",
        "GUI_POINTER_DRAG_THRESHOLD", "GUI_DOCK_RESERVED_BOTTOM", "GUI_WINDOW_DOCK_GAP", "GUI_WINDOW_SNAP_CENTER_GUTTER", "GUI_WINDOW_CENTERING_GAP",
        "GUI_ZSR_TITLEBAR_HEIGHT", "GUI_ZSR_CONTROL_STEP",
        "GUI_ZSR_CONTROL_HIT_RADIUS", "GUI_WINDOW_MAX_BUFFER_BYTES",
        "GUI_ZSR_CHROME_RADIUS", "GUI_ZSR_SHADOW_BLUR",
        "GUI_DESKTOP_ICON_SIZE", "GUI_DESKTOP_ICON_VERTICAL_GAP",
        "GUI_DESKTOP_ICON_RADIUS", "GUI_DESKTOP_ICON_HIT_WIDTH",
        "GUI_DESKTOP_ICON_TOP",
    ]
    for item in required:
        assert item in policy, f"GUI policy missing {item}"

    assert "#define TITLEBAR_HEIGHT GUI_TITLEBAR_HEIGHT" in header
    assert "wm_constrain_geometry(&x, &y, &w, &h, true)" in wm, "window creation bypasses geometry policy"
    assert "wm_content_bytes(w, h, &content_bytes)" in wm, "window buffer allocation lacks size validation"
    assert "GUI_WINDOW_MAX_BUFFER_BYTES" in wm, "window content buffer is not bounded"
    assert "wm_constrain_drag_position(win, &new_x, &new_y)" in wm, "drag can move a window outside screen bounds"
    assert "wm_apply_geometry(win, 0, work_y, fb_get_width(), work_h)" in wm, "maximize bypasses work-area geometry"
    assert "wm_apply_geometry(win, target_x, work_y, target_w, work_h)" in wm, "snap bypasses work-area geometry"

    assert "wm_title_button_hit(win, mx, my, GUI_TITLE_MINIMIZE_OFFSET)" in wm
    assert "wm_title_button_hit(win, mx, my, GUI_TITLE_CLOSE_OFFSET)" in wm
    assert "wm_title_button_hit(win, mx, my, GUI_TITLE_MAXIMIZE_OFFSET)" in wm
    assert "right_edge - GUI_TITLE_MINIMIZE_OFFSET" in wm
    assert "right_edge - GUI_TITLE_CLOSE_OFFSET" in wm
    assert "right_edge - GUI_TITLE_MAXIMIZE_OFFSET" in wm
    assert "Full-screen (Green" not in wm and "right_edge - 23" not in wm, "unwired fourth titlebar glyph remains"
    assert "else if (mx >= win->x + win->width - 90)" not in wm, "ambiguous minimize catch-all remains"

    assert "GUI_DOCK_ICON_SPACING" in desktop and "GUI_DOCK_PANEL_HEIGHT" in desktop
    assert "GUI_POINTER_DRAG_THRESHOLD" in desktop
    assert "wm_focus_top_visible();" in wm, "minimize/close must restore focus to a visible window"

    assert "#define ZSR_MIN_WINDOW_WIDTH     GUI_WINDOW_MIN_WIDTH" in zsr_header
    assert "#define ZSR_MIN_WINDOW_HEIGHT    GUI_WINDOW_MIN_HEIGHT" in zsr_header
    assert "#define ZSR_TITLEBAR_HEIGHT      GUI_ZSR_TITLEBAR_HEIGHT" in zsr_header
    assert "GUI_ZSR_CONTROL_STEP" in zsr and "GUI_ZSR_CONTROL_HIT_RADIUS" in zsr
    assert "zsr_clamp_window_to_desktop(g_wm_drag);" in zsr, "live ZSR drag bypasses desktop geometry policy"
    assert "zsr_alloc_window_buffer" in zsr and "GUI_WINDOW_MAX_BUFFER_BYTES" in zsr
    assert "compositor->main_window.bounds = nf;" in zsr, "active compositor frame is not synchronized after drag"
    assert "compositor->main_window.bounds = zsr_wm_frame_geometry(w);" in zsr
    assert "GUI_DESKTOP_ICON_SIZE" in zsr and "GUI_DESKTOP_ICON_VERTICAL_GAP" in zsr
    assert "GUI_DESKTOP_ICON_HIT_HEIGHT" in zsr
    assert "int iy = GUI_DESKTOP_ICON_TOP;" in zsr
    assert "GUI_ZSR_CHROME_RADIUS" in zsr and "GUI_ZSR_SHADOW_BLUR" in zsr
    assert "g_screen_h - GUI_DOCK_RESERVED_BOTTOM" in zsr
    assert "dock_top - GUI_WINDOW_DOCK_GAP" in zsr

    assert "bash ./tools/build_iso.sh" in bat and "errorlevel" in bat.lower()
    assert "BUILD_ISO.bat" in compatibility_bat
    assert "tools\\burn_usb.ps1" in burn_bat and 'call "%~dp0BUILD_ISO.bat"' in compatibility_bat
    assert "limine/limine.exe" in iso_script and "LIMINE_TOOL" in iso_script
    assert "$(LIMINE_TOOL) bios-install" in makefile
    assert "BOOTIA32.EFI" in iso_script
    assert "xorriso" in iso_script and "nasm" in iso_script and "limine" in iso_script
    assert "python3" in iso_script and "missing limine/ directory" in iso_script
    assert "tools/make_boot_bg.py" in makefile
    assert boot_png_script.is_file(), "boot PNG fallback generator missing"
    assert "python3 tools/verify_gui_policy.py" in makefile

    with tempfile.TemporaryDirectory(prefix="zarqaa-boot-png-") as temp_dir:
        generated = Path(temp_dir) / "boot_bg.png"
        subprocess.run([sys.executable, str(boot_png_script), str(generated)],
                       check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        png = generated.read_bytes()
        assert png[:8] == b"\x89PNG\r\n\x1a\n", "generated boot background is not PNG"
        assert struct.unpack(">II", png[16:24]) == (1280, 720), "boot PNG dimensions are wrong"

    print("PASS: centralized sizing, work-area, edge, drag and dock metrics")
    print("PASS: bounded window allocation and geometry validation")
    print("PASS: drag, snap and maximize share the same geometry rules")
    print("PASS: titlebar glyphs have exact, unique hit targets")
    print("PASS: ambiguous titlebar minimize catch-all removed")
    print("PASS: window focus is restored after minimize/close")
    print("PASS: active ZSR compositor shares sizing, controls, dock and drag rules")
    print("PASS: ZSR surface allocation is bounded and drag frame is synchronized")
    print("PASS: Windows BAT routes to verified ISO build pipeline")
    print("PASS: boot-art fallback generator creates valid 1280x720 PNG")
    print("GUI policy checks: 10/10 passed")
except (AssertionError, KeyError) as exc:
    print(f"FAIL: {exc}", file=sys.stderr)
    raise SystemExit(1)
