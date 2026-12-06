#!/usr/bin/env python3
"""Static invariants for the app host (desktop/app_host.c)."""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def read(rel):
    return (ROOT / rel).read_text(errors="replace")


failures = []


def require(cond, msg):
    if not cond:
        failures.append(msg)


host = read("desktop/app_host.c")
hdr = read("include/desktop/app_host.h")
wm = read("desktop/window_manager.c")
wmh = read("include/desktop/window_manager.h")
desk = read("desktop/desktop.c")
fb = read("drivers/framebuffer/framebuffer.c")
gapi = read("libzargraphics/graphics_api.c")
isr = read("kernel/isr.asm")  # SSE state is saved here or in the scheduler
idt = read("kernel/idt.c")
vfs = read("filesystem/vfs.c")
mk = read("Makefile")
zsr = read("gui/zml_smart_renderer.c")

# Trampolines replace the callbacks; the compositor call sites are untouched.
for fn in ("tr_draw", "tr_tick", "tr_mouse", "tr_key", "tr_resize"):
    require(re.search(r"static void %s\(" % fn, host), "missing trampoline " + fn)
for cb in ("on_draw", "on_tick", "on_mouse", "on_key", "on_resize"):
    require(re.search(r"win->%s = tr_" % cb, host), "attach must install a trampoline for " + cb)
require("w->on_mouse(w, mouse_x - ox, mouse_y - oy, left_down, right_down)" in zsr,
        "compositor on_mouse call sites must stay literal")

# Compositor never blocks on an app: only bounded try-locks on its side.
for fn in ("tr_draw", "tr_mouse", "tr_key", "tr_tick"):
    m = re.search(r"static void %s\(.*?\n}\n" % fn, host, re.S)
    require(m is not None, fn + " body not found")
    if m:
        require("spin_lock(" not in m.group(0), fn + " must not take an unbounded lock")
        require("task_yield" not in m.group(0), fn + " must not wait for the app")
require("ah_trylock" in host, "compositor-side locking must be bounded (ah_trylock)")

# Per-task render state.
require("gfx_tls_attach" in host and "gfx_tls_detach" in host, "app task must own a gfx_tls")
require("gfx_tls_get()" in fb and "static uint32_t *current_rt_buffer" not in fb,
        "framebuffer render target must be per task")
require("gfx_tls_get()" in gapi, "gapi context/immediate flag must be per task")
require("kernel/gui/gfx_tls.c" in mk and "desktop/app_host.c" in mk, "Makefile must build the host")

# Interrupts must preserve SSE state across task switches.
sched = read("kernel/scheduler.c")
require(("fxsave" in isr and "fxrstor" in isr) or ("fxsave" in sched and "fxrstor" in sched),
        "task switches must save/restore FPU/SSE state (apps use zpaint floats off the compositor task)")

# Kernel API v1 hooks are optional but must stay wired when the header exists.
require("AH_KAPI" in host and "kevent_wait_ms" in host and "task_set_qos" in host and "task_heartbeat" in host,
        "kernel API v1 integration (kevent/QoS/heartbeat) missing")

# Window integration.
require("void *host;" in wmh, "struct window needs the host pointer")
require("app_host_detach(win)" in wm, "wm_destroy_window must stop the app task first")
require("app_host_on_task()" in wm, "wm_* calls from app tasks must be deferred")
require("app_host_invalidate" in wm, "wm_invalidate_rect must be redirected for hosted windows")
require("app_host_attach(opened, app_id)" in desk, "desktop launch path must attach the host")
require("app_host_on_task()" in desk, "desktop_launch_app must defer when called from an app task")

# Fallback switch and policy.
require("ZARQAA_APPHOST_INLINE" in host, "inline fallback switch missing")
hosted = re.findall(r"case (APP_[A-Z0-9_]+):", host.split("ah_policy_hosted")[1].split("}")[0])
require(len(hosted) >= 7, "at least the seven first-wave apps must be hosted")
for app in ("APP_TEXT_EDITOR", "APP_CALCULATOR", "APP_FILE_MANAGER", "APP_WORD",
            "APP_PAINT", "APP_TASK_MANAGER", "APP_IMAGE_VIEWER"):
    require(app in hosted, app + " must be hosted")
require("APP_TERMINAL" not in hosted, "Terminal VT state must stay on its owning compositor thread")

# Not responding / crash containment.
for text in ("is not responding", "quit unexpectedly", "Force Quit", '"Wait"', "AH_HUNG_MS"):
    require(text in host, "missing: " + text)
require("0x23" in host and "keyboard_alt_pressed" in host, "Ctrl+Alt+H debug hang missing")
require("task_kill" in host, "Force Quit must kill the task")
require("app_host_fault" in idt and "app_host_fault" in host, "fault containment hook missing")

# Shared state used by app tasks is serialised.
require("vfs_lock" in vfs, "VFS must be locked")
require("dirty_lock" in read("kernel/gui/dirty_rect.c"), "dirty rect list must be locked")

# The compositor hook stays tiny.
hook = zsr.count("hw->host")
require(hook == 1, "ZSR hook should be a single block, found %d" % hook)

if failures:
    print("verify_apphost FAILED:")
    for f in failures:
        print("  -", f)
    sys.exit(1)
print("verify_apphost OK (%d hosted apps)" % len(hosted))
