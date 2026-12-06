#!/usr/bin/env python3
"""Static source-contract checks for ZarqaaOS window/input/compositor fixes."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]

def read(path: str) -> str:
    p = ROOT / path
    if not p.is_file():
        raise AssertionError(f"missing source file: {path}")
    return p.read_text(encoding="utf-8", errors="replace")

def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)

try:
    main = read("kernel/main.c")
    hid_h = read("include/drivers/usb/usb_hid.h")
    hid_c = read("drivers/usb/usb_hid.c")
    zsr_h = read("include/gui/zml_smart_renderer.h")
    zsr = read("gui/zml_smart_renderer.c")
    wm = read("desktop/window_manager.c")
    soft = read("kernel/graphics/software_renderer.c")
    hw = read("kernel/graphics/hardware_renderer.c")
    desktop = read("desktop/desktop.c")
    fb = read("drivers/framebuffer/framebuffer.c")
    makefile = read("Makefile")

    require("mouse_gui_frame_state_t" in hid_h and "mouse_get_gui_frame_state" in hid_h,
            "coherent GUI mouse snapshot API missing")
    snapshot = hid_c.split("void mouse_get_gui_frame_state", 1)[1].split("int mouse_get_x", 1)[0]
    require(snapshot.count("usb_pump();") == 1,
            "GUI pointer snapshot must poll HID exactly once")
    require("mouse_get_gui_frame_state(&mouse_frame)" in main,
            "main loop is not using the coherent GUI mouse snapshot")

    gui_event = main.split("void gui_mouse_event", 1)[1].split("extern void ac97_init", 1)[0]
    require("!left_down && !right_down" in gui_event,
            "pointer capture is not released when all mouse buttons are up")
    require("g_prev_right_down" in gui_event and "zsr_handle_mouse_up" in gui_event,
            "right-button release is not delivered to GUI")

    require("bool left_down" in zsr_h and "bool right_down" in zsr_h,
            "ZSR mouse move API lacks button state")
    require("g_wm_mouse_capture" in zsr and "w->on_mouse(w, mouse_x - ox, mouse_y - oy, left_down, right_down)" in zsr,
            "captured pointer motion is not delivered to the original app")
    require("if (g_window_open && !wm_pointer_captured && !g_wm_drag)" in zsr,
            "legacy shell still receives movement during a WM capture/drag")
    game = zsr.split("if (zr_game_active()) {", 1)[1].split("/* Drop stale drag/capture targets", 1)[0]
    require("g_wm_mouse_capture = NULL" in game,
            "fullscreen game takeover does not clear desktop pointer capture")
    require("w->on_mouse(w, g_mouse_x - ox, g_mouse_y - oy, false, false)" in zsr,
            "captured pointer release outside the content rect is not delivered")
    require("if (!wm_capture_released && !wm_drag_finished)" in zsr,
            "mouse-up is forwarded to both WM app and legacy shell")

    require("g_wm_drag_restore = hit_w->maximized || hit_w->snap_state != ZSR_SNAP_NONE" in zsr,
            "maximized/snapped titlebar drag does not restore before moving")
    require("g_wm_drag->id != g_wm_drag_id" in zsr,
            "drag target is not protected against window slot reuse")
    require("last_ids[i] != id" in zsr and "last_flags[i] != flags" in zsr,
            "z-order/visibility/minimize changes do not invalidate the scene")
    require("win->snap_state = 0" in wm and "win->saved_w = w" in wm,
            "reused window slots retain stale snap/restore geometry")
    require("g_gpu_content_dirty[i] = force && !uploaded" in zsr,
            "occluded GPU windows do not retain pending dirty content")

    require("RENDER_OP_DRAW_IMAGE" in soft and "fb_blend_pixel_clipped" in soft,
            "software renderer still drops image commands or ignores image clipping")
    require("fb_blend_pixel_clipped" in hw,
            "hardware renderer image alpha path is not clipped consistently")
    require(desktop.index("fb_swap();") < desktop.index("fb_reset_clip();", desktop.index("fb_swap();")),
            "legacy desktop resets dirty clip before queued commands are executed")
    require("fb_reset_clip();\n\n    /* Draw the optional ZR 3D overlay" in fb,
            "framebuffer does not restore full clip before the full-frame overlay")

    focus = wm.split("struct window *wm_get_focused(void)", 1)[1].split("struct window *wm_get_window_at_z", 1)[0]
    require("win->visible && !win->minimized" in focus,
            "focus resolver can return a hidden or minimized window")

    require("python3 tools/verify_windowing.py" in makefile,
            "windowing regression test is not wired into make check")

    print("PASS: coherent HID sample and mouse-button release routing")
    print("PASS: pointer capture continues outside window and releases safely")
    print("PASS: maximized/snapped titlebar drag and ID-safe drag target")
    print("PASS: z-order/visibility invalidates scene; occluded GPU dirty state persists")
    print("PASS: reused window slots reset saved geometry and snap state")
    print("PASS: software/hardware image renderers honor image alpha and clips")
    print("PASS: queued legacy render preserves dirty clip through presentation")
    print("PASS: focused window selection excludes hidden/minimized windows")
    print("NOTE: visual/QEMU interaction tests are still required.")
except (AssertionError, IndexError) as exc:
    print(f"FAIL: {exc}", file=sys.stderr)
    sys.exit(1)
