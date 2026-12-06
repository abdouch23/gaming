# App host

Each hosted window-manager app runs on its own kernel task. The compositor still
calls `win->on_draw/on_tick/on_mouse/on_key/on_resize`, but after launch those
pointers are trampolines (`desktop/app_host.c`), so no compositor call site changes.

## Flow
- `desktop_launch_app()` calls the app's `*_open()` on the compositor thread (cheap: allocate
  window + state), then `app_host_attach()` swaps in the trampolines and starts the task.
- The first frame is produced on the app task. Until it is published the window shows a
  placeholder (dark background, spinner, "Opening <app>...").
- **Frames**: the app draws into a persistent private back buffer, copies it to `pub` and sets
  `frame_ready`. The compositor trampoline try-locks and swaps `win->content_buffer` with `pub`
  (pointer swap, never blocks; if the app is mid-publish it retries next frame). The app stops
  drawing while an unconsumed frame is pending (back-pressure), so a hidden/minimized app idles.
- **Input**: `on_mouse`/`on_key` are queued (96 entries); consecutive mouse events with the same
  button state are coalesced; order is preserved. Capture/drag semantics are unchanged because
  ZSR still produces the same event stream, only executed on the app task.
- **wm_* from app tasks**: `wm_destroy_window`, `wm_focus_window`, `desktop_launch_app`, paint's
  maximize, the file manager's open-with and the gallery's set-wallpaper are deferred with
  `app_host_defer()` and run from `app_host_pump()` on the compositor side. `wm_invalidate_rect`
  records the dirty hint locally.
- **Per-task render state** (`include/gui/gfx_tls.h`): framebuffer target/base target, gapi
  context and immediate flag are per task. A target equal to `win->content_buffer` is redirected
  to the app's back buffer, so unmodified `fb_set_render_target(win->content_buffer, ...)` code works.
  Apps that touch pixels directly use `app_host_pixels(win)`.
- **Not responding**: if the task stops looping for 3 s while it has pending input, a frame
  request or ticks, the window shows its last frame dimmed with a glass panel "<App> is not
  responding" with **Wait** (re-arms for 8 s) and **Force Quit** (kills the task, frees its
  resources, destroys the window). Debug: **Ctrl+Alt+H** hangs the focused hosted app.
- **Crash containment**: a CPU exception in a hosted app task is caught in `isr_handler`
  (`app_host_fault`), the task exits, and the window shows "<App> quit unexpectedly" with Close.
- **Kernel API v1** (when `kernel/sync.h` exists): `kevent` wakes (no busy polling),
  `task_set_qos` (focused = FOREGROUND, other = DEFAULT, minimized/hidden = BACKGROUND),
  `task_heartbeat` + watchdog. Without it the task polls with `task_yield()`.

## Hosted apps
Terminal, Calculator, File Manager, Zarqaa Word, Zarqaa Studio (Paint), Boot Logger, Zarqaa
Gallery, Notepad+, Task Manager, Calendar, Clock, About, 2048, Minesweeper.

Everything else runs inline exactly as before (Settings and Storage Detector call compositor
or hardware code, browsers/players/benchmark are heavy or use GPU state). To change the set edit
`ah_policy_hosted()`. Build with `-DZARQAA_APPHOST_INLINE` to run all apps inline.

## Thread-safety changes
- Per-task framebuffer/gapi state (`kernel/gui/gfx_tls.c`).
- VFS: recursive lock (`filesystem/vfs.c`, `kmutex_t` when the kernel API exists).
- `dirty_rect_*` list and the WM clipboard are locked; terminal stdout is queued and folded in
  on the terminal's own task; USB polling stays on the compositor task.
- Heap and font caches: the heap has its own lock (kernel track); the glyph caches are lazily
  initialised but idempotent.

## Limitations
- Task stacks are 32 KiB; a hosted app with very large locals can overflow it.
- A task killed while holding a kernel lock (heap, VFS) can leave it held.
- Direct writes to `win->content_buffer` during a resize race (use `app_host_pixels`).
