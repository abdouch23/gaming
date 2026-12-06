/*
 * App host: runs each window-manager app on its own kernel task.
 *
 * The compositor keeps calling win->on_draw/on_tick/on_mouse/on_key exactly as
 * before, but after app_host_attach() those pointers are trampolines. The real
 * callbacks run on the app's task, drawing into a private back buffer; the
 * compositor only ever swaps in the latest finished frame and queues input.
 *
 * Build with -DZARQAA_APPHOST_INLINE to run every app inline (old behaviour).
 */
#ifndef DESKTOP_APP_HOST_H
#define DESKTOP_APP_HOST_H

#include "zarqaa/types.h"

struct window;

void app_host_init(void);

/* Decide whether app_id is hosted and, if so, take over its callbacks. Call on
 * the compositor thread right after the app's open function returned. */
bool app_host_attach(struct window *win, int app_id);

/* Stop/kill the window's task and free host resources (compositor thread). */
void app_host_detach(struct window *win);

/* True when the calling task is an app task (wm_* calls must be deferred). */
bool app_host_on_task(void);

/* wm_invalidate_rect from an app task: record locally. True when consumed. */
bool app_host_invalidate(struct window *win, int x, int y, int w, int h);

/* Run fn(arg) later on the compositor side (from app_host_pump). */
bool app_host_defer(void (*fn)(void *), void *arg);

/* Destroy a window later on the compositor side (safe from app tasks). */
void app_host_request_destroy(struct window *win);

/* Pixel buffer an app should write directly: its private back buffer when
 * called on that window's app task, win->content_buffer otherwise. Returns
 * NULL while the buffer size and the window size disagree (mid-resize). */
uint32_t *app_host_pixels(struct window *win);

/* Compositor-side housekeeping: deferred calls, watchdog, QoS. Cheap and
 * rate-limited; called from wm_get_focused() and the on_tick trampoline. */
void app_host_pump(void);

/* Window focus/minimize changed: re-apply task QoS classes. */
void app_host_focus_changed(void);

/* CPU exception hook (kernel/idt.c). Returns true when the fault was inside a
 * hosted app task and has been contained (frame rewritten to exit the task). */
struct interrupt_frame;
bool app_host_fault(struct interrupt_frame *frame);

/* Number of hosted windows (diagnostics / verify scripts). */
int app_host_count(void);

#endif /* DESKTOP_APP_HOST_H */
