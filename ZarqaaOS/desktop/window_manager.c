/*
 * Zarqaa OS 0.1 - Window Manager
 * Creator: Abdelhak Chabbi
 */

#include "desktop/window_manager.h"
#include "drivers/framebuffer.h"
#include "drivers/usb/usb_hid.h"
#include "gui/graphics.h"
#include "gui/dirty_rect.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"
#include "gui/zml_smart_renderer.h"
#include "desktop/app_host.h"
#include "kernel/spinlock.h"

// --- Custom Geometry Drawing Helpers for Theme ---
static void gfx_draw_triangle_up(int cx, int cy, color_t fill, color_t stroke) {
    for (int y = 0; y < 13; y++) {
        int w = (y * 14) / 13;
        fb_draw_line(cx - w/2, cy - 6 + y, cx + w/2, cy - 6 + y, fill);
    }
    fb_draw_line(cx, cy - 7, cx + 7, cy + 6, stroke);
    fb_draw_line(cx, cy - 7, cx - 7, cy + 6, stroke);
    fb_draw_line(cx - 7, cy + 6, cx + 7, cy + 6, stroke);
}

static void gfx_draw_triangle_down(int cx, int cy, color_t fill, color_t stroke) {
    for (int y = 0; y < 13; y++) {
        int w = (y * 14) / 13;
        fb_draw_line(cx - w/2, cy + 6 - y, cx + w/2, cy + 6 - y, fill);
    }
    fb_draw_line(cx, cy + 7, cx + 7, cy - 6, stroke);
    fb_draw_line(cx, cy + 7, cx - 7, cy - 6, stroke);
    fb_draw_line(cx - 7, cy - 6, cx + 7, cy - 6, stroke);
}


static struct window windows[MAX_WINDOWS];
static int z_order[MAX_WINDOWS];
static int window_count = 0;
static int next_win_id = 1;

static char wm_clipboard_data[8192] = {0};


/* Geometry rules are shared by create, snap, maximize, restore and drag. */
static bool wm_content_bytes(int w, int h, size_t *out_bytes) {
    if (w <= 0 || h <= 0 || !out_bytes) return false;
    uint64_t pixels = (uint64_t)(unsigned)w * (uint64_t)(unsigned)h;
    if (pixels > (uint64_t)SIZE_MAX / sizeof(uint32_t)) return false;
    uint64_t bytes = pixels * sizeof(uint32_t);
    if (bytes > GUI_WINDOW_MAX_BUFFER_BYTES) return false;
    *out_bytes = (size_t)bytes;
    return true;
}

static int wm_clamp_int(int value, int low, int high) {
    if (high < low) high = low;
    if (value < low) return low;
    if (value > high) return high;
    return value;
}

/* Keep standard windows inside the usable screen.  A full-screen request is
 * the only exception; Power Menu uses that path and is marked frameless. */
static bool wm_constrain_geometry(int *x, int *y, int *w, int *h,
                                  bool allow_fullscreen) {
    if (!x || !y || !w || !h) return false;
    int sw = fb_get_width();
    int sh = fb_get_height();
    if (sw <= 0 || sh <= GUI_TOP_BAR_HEIGHT + GUI_TITLEBAR_HEIGHT + 32) return false;

    if (allow_fullscreen && *x == 0 && *y == 0 &&
        *w >= sw && *h >= sh) {
        *x = 0; *y = 0; *w = sw; *h = sh;
        return true;
    }

    int max_w = sw - (2 * GUI_WINDOW_EDGE_MARGIN);
    int min_y = GUI_TOP_BAR_HEIGHT + GUI_TITLEBAR_HEIGHT;
    int max_h = GUI_WINDOW_BOTTOM_LIMIT(sh) - min_y;
    if (max_w < 1 || max_h < 1) return false;

    int min_w = GUI_WINDOW_MIN_WIDTH < max_w ? GUI_WINDOW_MIN_WIDTH : max_w;
    int min_h = GUI_WINDOW_MIN_HEIGHT < max_h ? GUI_WINDOW_MIN_HEIGHT : max_h;
    *w = wm_clamp_int(*w, min_w, max_w);
    *h = wm_clamp_int(*h, min_h, max_h);
    *x = wm_clamp_int(*x, GUI_WINDOW_EDGE_MARGIN,
                      sw - *w - GUI_WINDOW_EDGE_MARGIN);
    *y = wm_clamp_int(*y, min_y, GUI_WINDOW_BOTTOM_LIMIT(sh) - *h);
    return true;
}

static void wm_constrain_drag_position(const struct window *win,
                                       int *x, int *y) {
    if (!win || !x || !y) return;
    int sw = fb_get_width();
    int sh = fb_get_height();
    int min_y = GUI_TOP_BAR_HEIGHT + TITLEBAR_HEIGHT;
    int max_x = sw - win->width - GUI_WINDOW_EDGE_MARGIN;
    int max_y = GUI_WINDOW_BOTTOM_LIMIT(sh) - win->height;
    *x = wm_clamp_int(*x, GUI_WINDOW_EDGE_MARGIN, max_x);
    *y = wm_clamp_int(*y, min_y, max_y);
}

/* Apply geometry atomically: allocate the replacement buffer before freeing
 * the old one, then rebuild the surface and notify the application. */
static bool wm_apply_geometry(struct window *win, int x, int y, int w, int h) {
    if (!win || win->id == 0) return false;
    bool fullscreen = win->frameless && x == 0 && y == 0;
    if (!wm_constrain_geometry(&x, &y, &w, &h, fullscreen)) return false;

    size_t bytes = 0;
    if (!wm_content_bytes(w, h, &bytes)) return false;
    uint32_t *replacement = win->content_buffer;
    bool dimensions_changed = (w != win->width || h != win->height);
    if (dimensions_changed) {
        replacement = (uint32_t *)kmalloc(bytes);
        if (!replacement) return false;
        memset(replacement, 0, bytes);
    }

    int old_x = win->x, old_y = win->y;
    int old_w = win->width, old_h = win->height;
    dirty_rect_add(old_x - 8, old_y - TITLEBAR_HEIGHT - 8,
                   old_w + 16, old_h + TITLEBAR_HEIGHT + 16);

    if (dimensions_changed) {
        surface_destroy(&win->surface);
        if (win->content_buffer) kfree(win->content_buffer);
        win->content_buffer = replacement;
    }
    win->x = x; win->y = y; win->width = w; win->height = h;
    if (dimensions_changed) {
        surface_init(&win->surface, x, y, w, h);
        if (win->on_resize) win->on_resize(win, w, h);
    }
    win->needs_redraw = true;
    dirty_rect_add(x - 8, y - TITLEBAR_HEIGHT - 8,
                   w + 16, h + TITLEBAR_HEIGHT + 16);
    return true;
}

static bool wm_title_button_hit(const struct window *win, int mx, int my,
                                int center_offset) {
    if (!win) return false;
    int cx = win->x + win->width - center_offset;
    int cy = win->y - (TITLEBAR_HEIGHT / 2);
    return mx >= cx - GUI_TITLE_BUTTON_HALF_HIT &&
           mx <= cx + GUI_TITLE_BUTTON_HALF_HIT &&
           my >= cy - GUI_TITLE_BUTTON_HALF_HIT &&
           my <= cy + GUI_TITLE_BUTTON_HALF_HIT;
}

static spinlock_t wm_clipboard_lock = SPINLOCK_INIT;

void wm_set_clipboard(const char *text) {
    if (!text) return;
    uint64_t f = spin_lock_irqsave(&wm_clipboard_lock);
    strncpy(wm_clipboard_data, text, sizeof(wm_clipboard_data) - 1);
    wm_clipboard_data[sizeof(wm_clipboard_data) - 1] = '\0';
    spin_unlock_irqrestore(&wm_clipboard_lock, f);
}

const char *wm_get_clipboard(void) {
    return wm_clipboard_data;
}

bool wm_enable_shadows = false; // Disable slow shadows to fix FPS drops

void wm_init(void) {
    for (int i = 0; i < MAX_WINDOWS; i++) {
        windows[i].id = 0;
        z_order[i] = -1;
    }
}

struct window *wm_create_window(const char *title, int x, int y, int w, int h) {
    if (window_count >= MAX_WINDOWS) return NULL;

    int slot = -1;
    for (int i = 0; i < MAX_WINDOWS; i++) {
        if (windows[i].id == 0) {
            slot = i;
            break;
        }
    }
    if (slot == -1) return NULL;

    if (!wm_constrain_geometry(&x, &y, &w, &h, true)) return NULL;
    /* Cascade: a new window landing on an existing window's corner would hide
     * it completely, so step it down-right until its titlebar is distinct. */
    for (int tries = 0; tries < MAX_WINDOWS && !(x == 0 && y == 0); tries++) {
        bool clash = false;
        for (int i = 0; i < MAX_WINDOWS; i++) {
            struct window *o = &windows[i];
            if (o->id == 0 || !o->visible || o->minimized || o->frameless) continue;
            int dx = o->x - x, dy = o->y - y;
            if (dx > -24 && dx < 24 && dy > -24 && dy < 24) { clash = true; break; }
        }
        if (!clash) break;
        x += 36;
        y += 32;
        if (x + w > fb_get_width() - GUI_WINDOW_EDGE_MARGIN ||
            y + h > GUI_WINDOW_BOTTOM_LIMIT(fb_get_height())) {
            x = GUI_WINDOW_EDGE_MARGIN + 24 * (tries + 1);
            y = GUI_TOP_BAR_HEIGHT + GUI_TITLEBAR_HEIGHT;
        }
        if (!wm_constrain_geometry(&x, &y, &w, &h, false)) return NULL;
    }
    size_t content_bytes = 0;
    if (!wm_content_bytes(w, h, &content_bytes)) return NULL;

    struct window *win = &windows[slot];
    uint32_t *content = (uint32_t *)kmalloc(content_bytes);
    if (!content) return NULL;
    memset(content, 0, content_bytes);
    win->id = next_win_id++;
    win->app_id = -1;
    win->content_opaque = false;
    strncpy(win->title, title, 63);
    win->title[63] = '\0';
    win->x = x;
    win->y = y;
    win->width = w;
    win->height = h;
    win->visible = true;
    win->minimized = false;
    win->maximized = false;
    win->focused = true;
    win->dragging = false;
    win->selected = false;
    win->needs_redraw = true;
    win->frameless = false;
    /* Reset all geometry/gesture state on slot reuse. An old snap_state or
     * saved rectangle made a newly-created window inherit the previous
     * window's maximize/drag behavior and could cause overlap/ghost artifacts. */
    win->saved_x = x;
    win->saved_y = y;
    win->saved_w = w;
    win->saved_h = h;
    win->snap_state = 0; /* ZSR_SNAP_NONE */
    win->drag_offset_x = 0;
    win->drag_offset_y = 0;
    win->dirty_x = 0;
    win->dirty_y = 0;
    win->dirty_w = -1;   /* whole window */
    win->dirty_h = -1;
    win->content_buffer = content;
    win->frame_cache = NULL;
    win->shadow_cache = NULL;
    win->frame_cache_valid = false;
    win->shadow_cache_valid = false;
    surface_init(&win->surface, x, y, w, h);
    win->on_draw = NULL;
    win->on_resize = NULL;
    win->on_key = NULL;
    win->on_mouse = NULL;
    win->on_close = NULL;
    win->on_tick = NULL;
    win->user_data = NULL;
    win->host = NULL;

    z_order[window_count++] = slot;
    kprintf("[WM] Window Created: '%s' (ID: %d) at X:%d Y:%d W:%d H:%d\n", title, win->id, x, y, w, h);
    
    dirty_rect_add(x - 10, y - TITLEBAR_HEIGHT - 10, w + 20, h + TITLEBAR_HEIGHT + 20);
    
    wm_focus_window(win);
    return win;
}

void wm_destroy_window(struct window *win) {
    if (!win || win->id == 0) return;
    /* An app closing itself runs on its own task: finish on the compositor. */
    if (app_host_on_task()) { app_host_request_destroy(win); return; }
    app_host_detach(win);

    kprintf("[WM] Window Destroyed: '%s' (ID: %d)\n", win->title, win->id);

    // Add dirty rect before destroying so the background redraws over it
    dirty_rect_add(win->x - 5, win->y - TITLEBAR_HEIGHT - 5, win->width + 10, win->height + TITLEBAR_HEIGHT + 10);

    kprintf("[WM] Destroy calling on_close\n");
    if (win->on_close) win->on_close(win);
    kprintf("[WM] Destroy calling surface_destroy\n");
    surface_destroy(&win->surface);
    if (win->content_buffer) {
        kfree(win->content_buffer);
        win->content_buffer = NULL;
    }
    if (win->frame_cache) {
        kfree(win->frame_cache);
        win->frame_cache = NULL;
    }
    if (win->shadow_cache) {
        kfree(win->shadow_cache);
        win->shadow_cache = NULL;
    }
    win->frame_cache_valid = false;
    win->shadow_cache_valid = false;
    kprintf("[WM] Destroy finishing\n");

    /* Make the slot inert before touching z_order. A stale visible/id=0 slot
     * used to be drawn by the compositor after a double close or an interrupted
     * drag, which looked like a window ghost that survived until reboot. */
    win->id = 0;
    win->visible = false;
    win->minimized = true;
    win->focused = false;
    win->selected = false;
    win->on_draw = NULL;
    win->on_tick = NULL;
    win->on_mouse = NULL;
    win->on_key = NULL;
    win->on_close = NULL;

    /* Remove *every* z_order entry that references this slot. Removing only
     * the first match left duplicates (and a counted stale slot) when an
     * earlier destroy had already compacted the array. */
    int dst = 0;
    for (int i = 0; i < window_count; ++i) {
        if (z_order[i] < 0 || z_order[i] >= MAX_WINDOWS) continue;
        if (&windows[z_order[i]] == win) continue;
        z_order[dst++] = z_order[i];
    }
    window_count = dst;
    for (int i = window_count; i < MAX_WINDOWS; ++i)
        z_order[i] = -1;

    /* A destroyed top window must not remain the keyboard focus.  Promote
     * the highest remaining visible, non-minimized window immediately. */
    win->focused = false;
    wm_focus_top_visible();
}

static void wm_focus_cb(void *p) { wm_focus_window((struct window *)p); }

void wm_focus_window(struct window *win) {
    if (!win || win->id == 0 || !win->visible || win->minimized) return;
    if (app_host_on_task()) { app_host_defer(wm_focus_cb, win); return; }
    app_host_focus_changed();
    
    // Only log if it wasn't already focused to avoid spam
    if (!win->focused) {
        kprintf("[WM] Window Focused: '%s' (ID: %d)\n", win->title, win->id);
    }
    
    for (int i = 0; i < window_count; i++) {
        windows[z_order[i]].focused = false;
    }
    win->focused = true;
    
    // Move to front (highest z-order)
    int target = -1;
    for (int i = 0; i < window_count; i++) {
        if (&windows[z_order[i]] == win) {
            target = i;
            break;
        }
    }
    if (target != -1) {
        int slot = z_order[target];
        for (int i = target; i < window_count - 1; i++) {
            z_order[i] = z_order[i + 1];
        }
        z_order[window_count - 1] = slot;
    }
    
    dirty_rect_add(win->x - 10, win->y - TITLEBAR_HEIGHT - 10, win->width + 20, win->height + TITLEBAR_HEIGHT + 20);
}

int wm_get_window_count(void) { return window_count; }

/* ── Multi-window selection ─────────────────────────────────────────────── */

static bool g_band_active = false;
static int  g_band_x0, g_band_y0, g_band_x1, g_band_y1;
static bool g_band_additive = false;
static bool g_selection_prev_left = false;
static int  g_selection_gen = 0;

int wm_selection_generation(void) { return g_selection_gen; }

/* Deterministic self-test for the rubber band (no pointer needed): select
 * everything inside a full work-area rectangle and report the count. */
void wm_selection_selftest(void) {
    wm_clear_selection();
    wm_band_begin(0, TITLEBAR_HEIGHT + 30, false);
    wm_band_update(fb_get_width(), fb_get_height() - 100);
    wm_band_end();
    kprintf("[WM] band selftest: %d selected\n", wm_selected_count());
}

/* Full frame rectangle (titlebar included) plus a small margin for the
 * selection outline. */
static void wm_frame_rect(struct window *w, int *x, int *y, int *rw, int *rh) {
    int top = w->frameless ? w->y : w->y - TITLEBAR_HEIGHT;
    *x = w->x - 3;
    *y = top - 3;
    *rw = w->width + 6;
    *rh = w->height + (w->frameless ? 0 : TITLEBAR_HEIGHT) + 6;
}

static void wm_repaint_frame(struct window *w) {
    int x, y, ww, hh;
    wm_frame_rect(w, &x, &y, &ww, &hh);
    dirty_rect_add(x, y, ww, hh);
}

static void wm_set_selected(struct window *w, bool on) {
    if (!w || w->id == 0 || w->selected == on) return;
    w->selected = on;
    g_selection_gen++;
    wm_repaint_frame(w);
}

bool wm_is_selected(struct window *win) { return win && win->selected; }

int wm_selected_count(void) {
    int n = 0;
    for (int i = 0; i < window_count; i++)
        if (windows[i].id && windows[i].selected) n++;
    return n;
}

void wm_clear_selection(void) {
    for (int i = 0; i < window_count; i++)
        wm_set_selected(&windows[i], false);
}

void wm_select_window(struct window *win, bool additive) {
    if (!win || win->id == 0) {
        if (!additive) wm_clear_selection();
        return;
    }
    if (additive) {
        wm_set_selected(win, !win->selected);        /* Ctrl+click toggles */
    } else {
        for (int i = 0; i < window_count; i++)
            if (&windows[i] != win) wm_set_selected(&windows[i], false);
        wm_set_selected(win, true);
    }
    kprintf("[WM] select '%s' (%d selected)\n", win->title, wm_selected_count());
}

void wm_select_all(void) {
    int n = 0;
    for (int i = 0; i < window_count; i++) {
        struct window *w = &windows[i];
        if (!w->id || !w->visible || w->minimized) continue;
        wm_set_selected(w, true);
        n++;
    }
    kprintf("[WM] select all: %d window(s)\n", n);
}

void wm_minimize_selected(void) {
    int n = 0;
    for (int i = 0; i < window_count; i++) {
        struct window *w = &windows[i];
        if (!w->id || !w->selected || w->minimized) continue;
        wm_repaint_frame(w);
        w->selected = false;
        w->minimized = true;
        n++;
    }
    /* Keep keyboard focus on a window that is still on screen. */
    if (n > 0) wm_focus_top_visible();
    kprintf("[WM] minimized %d selected window(s)\n", n);
}

void wm_close_selected(void) {
    /* Collect first: wm_destroy_window compacts z_order while we iterate. */
    static struct window *victims[MAX_WINDOWS];
    int n = 0;
    for (int i = 0; i < window_count; i++)
        if (windows[i].id && windows[i].selected) victims[n++] = &windows[i];
    for (int i = 0; i < n; i++) wm_destroy_window(victims[i]);
    if (n > 0) wm_focus_top_visible();
    kprintf("[WM] closed %d selected window(s)\n", n);
}

bool wm_selection_band(int *x, int *y, int *w, int *h) {
    if (!g_band_active) return false;
    int x0 = g_band_x0 < g_band_x1 ? g_band_x0 : g_band_x1;
    int y0 = g_band_y0 < g_band_y1 ? g_band_y0 : g_band_y1;
    int x1 = g_band_x0 > g_band_x1 ? g_band_x0 : g_band_x1;
    int y1 = g_band_y0 > g_band_y1 ? g_band_y0 : g_band_y1;
    if (x) *x = x0;
    if (y) *y = y0;
    if (w) *w = x1 - x0;
    if (h) *h = y1 - y0;
    return true;
}

static void wm_band_repaint(void) {
    int x, y, w, h;
    if (!wm_selection_band(&x, &y, &w, &h)) return;
    dirty_rect_add(x - 2, y - 2, w + 4, h + 4);
}

/* ── Rubber-band control (called by the live compositor) ─────────────────── */

static bool wm_rects_intersect(int ax, int ay, int aw, int ah,
                               int bx, int by, int bw, int bh);

void wm_band_begin(int x, int y, bool additive) {
    if (!additive) wm_clear_selection();
    g_band_additive = additive;
    g_band_active = true;
    g_band_x0 = g_band_x1 = x;
    g_band_y0 = g_band_y1 = y;
    g_selection_gen++;
    wm_band_repaint();
    kprintf("[WM] band start at %d,%d%s\n", x, y, additive ? " (add)" : "");
}

void wm_band_update(int x, int y) {
    if (!g_band_active) return;
    wm_band_repaint();                 /* erase previous outline */
    g_band_x1 = x;
    g_band_y1 = y;
    wm_band_repaint();                 /* repaint at the new corner */
}

void wm_band_end(void) {
    if (!g_band_active) return;
    int bx, by, bw, bh;
    wm_selection_band(&bx, &by, &bw, &bh);
    int sel = 0;
    for (int i = 0; i < window_count; i++) {
        struct window *w = &windows[i];
        if (!w->id || !w->visible || w->minimized) continue;
        int fx, fy, fw, fh;
        wm_frame_rect(w, &fx, &fy, &fw, &fh);
        if (wm_rects_intersect(bx, by, bw, bh, fx, fy, fw, fh)) {
            wm_set_selected(w, true);
            sel++;
        }
    }
    g_band_active = false;
    g_selection_gen++;
    wm_band_repaint();
    kprintf("[WM] band select: %d window(s)%s\n", sel, g_band_additive ? " (add)" : "");
}

/* Topmost window whose frame contains the point (titlebar counts). */
static struct window *wm_window_hit(int mx, int my) {
    for (int i = window_count - 1; i >= 0; i--) {
        struct window *w = &windows[z_order[i]];
        if (!w->id || !w->visible || w->minimized) continue;
        int top = w->frameless ? w->y : w->y - TITLEBAR_HEIGHT;
        if (mx >= w->x && mx < w->x + w->width &&
            my >= top && my < w->y + w->height)
            return w;
    }
    return NULL;
}

static bool wm_rects_intersect(int ax, int ay, int aw, int ah,
                               int bx, int by, int bw, int bh) {
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

/* Draw the rubber band only: selected windows get no outline (a plain click
 * selects, and a permanent frame was visual noise). */
static void wm_render_selection(void) {
    int x, y, w, h;
    if (wm_selection_band(&x, &y, &w, &h) && w > 0 && h > 0) {
        fb_fill_rect_alpha(x, y, w, h, 0x4DA3FF, 40);
        fb_draw_rect(x, y, w + 1, h + 1, 0xFF4DA3FF);
    }
}

/* Union a changed rectangle into the window's pending upload rect.
 * dirty_w states: 0 = nothing pending, -1 = whole window, >0 = a rectangle.
 * A zero/negative size (or an already-full window) keeps the whole-window mark. */
void wm_invalidate_rect(struct window *win, int x, int y, int w, int h) {
    if (!win) return;
    if (win->host && app_host_invalidate(win, x, y, w, h)) return;
    win->needs_redraw = true;
    if (w <= 0 || h <= 0 || win->dirty_w < 0) { win->dirty_w = -1; win->dirty_h = -1; return; }
    if (win->dirty_w == 0 || win->dirty_h == 0) {          /* nothing pending yet */
        win->dirty_x = x; win->dirty_y = y;
        win->dirty_w = w; win->dirty_h = h;
        return;
    }
    int x0 = x < win->dirty_x ? x : win->dirty_x;
    int y0 = y < win->dirty_y ? y : win->dirty_y;
    int x1 = (x + w) > (win->dirty_x + win->dirty_w) ? (x + w) : (win->dirty_x + win->dirty_w);
    int y1 = (y + h) > (win->dirty_y + win->dirty_h) ? (y + h) : (win->dirty_y + win->dirty_h);
    win->dirty_x = x0;
    win->dirty_y = y0;
    win->dirty_w = x1 - x0;
    win->dirty_h = y1 - y0;
}

struct window *wm_get_focused(void) {
    app_host_pump();
    /* The last z-order slot is not necessarily focusable: minimized or hidden
     * windows may remain in the stack.  Resolve focus from the topmost live
     * visible window instead of returning a stale/invisible slot. */
    for (int i = window_count - 1; i >= 0; --i) {
        int slot = z_order[i];
        if (slot < 0 || slot >= MAX_WINDOWS) continue;
        struct window *win = &windows[slot];
        if (win->id != 0 && win->visible && !win->minimized)
            return win;
    }
    return NULL;
}

/* Window at a given stacking position: index 0 is the bottom of the Z-order,
 * index (window_count - 1) is the top. */
struct window *wm_get_window_at_z(int index) {
    if (index < 0 || index >= window_count) return NULL;
    return &windows[z_order[index]];
}

struct window *wm_focus_top_visible(void) {
    for (int i = window_count - 1; i >= 0; i--) {
        struct window *w = &windows[z_order[i]];
        if (w->visible && !w->minimized) {
            wm_focus_window(w);
            return w;
        }
    }
    return NULL;
}

struct window *wm_find_window_by_title(const char *title) {
    for (int i = 0; i < window_count; i++) {
        struct window *win = &windows[z_order[i]];
        if (strcmp(win->title, title) == 0) {
            return win;
        }
    }
    return NULL;
}

bool wm_has_maximized_window(void) {
    for (int i = 0; i < window_count; i++) {
        struct window *win = &windows[i];
        if (win->id != 0 && win->visible && !win->minimized && win->maximized) {
            return true;
        }
    }
    return false;
}

bool wm_update(bool left_clicked) {
    int mx = mouse_get_x();
    int my = mouse_get_y();
    bool left_pressed = mouse_left_pressed();
    bool right_clicked = mouse_right_clicked();

    // Check keyboard input for focused window
    struct window *focused = wm_get_focused();
    if (focused && focused->on_key) {
        struct key_event ev;
        while (keyboard_poll_event(&ev)) {
            if (!ev.is_release) {
                focused->on_key(focused, ev.c, ev.scancode);
                focused->needs_redraw = true;
                dirty_rect_add(focused->x - 5, focused->y - TITLEBAR_HEIGHT - 5, focused->width + 10, focused->height + TITLEBAR_HEIGHT + 10);
            }
        }
    }

    // Process mouse from top to bottom
    bool handled_mouse = false;
    
    // Check dragging
    for (int i = window_count - 1; i >= 0; i--) {
        struct window *win = &windows[z_order[i]];
        if (!win->visible || win->minimized) continue;
        
        if (win->dragging) {
            if (!left_pressed) {
                win->dragging = false;
                
                // Aero Snap Logic
                int sw = fb_get_width();
                int sh = fb_get_height();
                
                if (mx <= GUI_WINDOW_SNAP_EDGE ||
                    mx >= sw - GUI_WINDOW_SNAP_EDGE ||
                    my <= GUI_WINDOW_SNAP_EDGE) {
                    if (!win->maximized) {
                        win->saved_x = win->x;
                        win->saved_y = win->y;
                        win->saved_w = win->width;
                        win->saved_h = win->height;
                    }
                    int work_y = GUI_TOP_BAR_HEIGHT + TITLEBAR_HEIGHT;
                    int work_h = GUI_WINDOW_BOTTOM_LIMIT(sh) - work_y;
                    int target_x = 0, target_w = sw;
                    if (mx <= GUI_WINDOW_SNAP_EDGE) {
                        target_w = sw / 2;
                    } else if (mx >= sw - GUI_WINDOW_SNAP_EDGE) {
                        target_x = sw / 2;
                        target_w = sw - target_x;
                    }
                    if (wm_apply_geometry(win, target_x, work_y, target_w, work_h))
                        win->maximized = true;
                }
            } else {
                int new_x = mx - win->drag_offset_x;
                int new_y = my - win->drag_offset_y;
                wm_constrain_drag_position(win, &new_x, &new_y);
                
                if (win->x != new_x || win->y != new_y) {
                    // Add dirty rect for old position
                    dirty_rect_add(win->x - 5, win->y - TITLEBAR_HEIGHT - 5, win->width + 10, win->height + TITLEBAR_HEIGHT + 10);
                    win->x = new_x;
                    win->y = new_y;
                    // Add dirty rect for new position
                    dirty_rect_add(win->x - 5, win->y - TITLEBAR_HEIGHT - 5, win->width + 10, win->height + TITLEBAR_HEIGHT + 10);
                }
            }
            handled_mouse = true;
            break;
        }
    }

    if (!handled_mouse) {
        for (int i = window_count - 1; i >= 0; i--) {
            struct window *win = &windows[z_order[i]];
            if (!win->visible || win->minimized) continue;

            // Check decorations (only if clicked and not frameless)
            if (left_clicked && !win->frameless && mx >= win->x && mx < win->x + win->width &&
                my >= win->y - TITLEBAR_HEIGHT && my < win->y) {
                
                wm_focus_window(win);
                
                /* Exact hit targets match the three visible titlebar controls.
                 * No hidden catch-all region may reinterpret a click as Minimize. */
                if (wm_title_button_hit(win, mx, my, GUI_TITLE_MINIMIZE_OFFSET)) {
                    dirty_rect_add(win->x - 8, win->y - TITLEBAR_HEIGHT - 8,
                                   win->width + 16, win->height + TITLEBAR_HEIGHT + 16);
                    win->minimized = true;
                    win->focused = false;
                    wm_focus_top_visible();
                } else if (wm_title_button_hit(win, mx, my, GUI_TITLE_CLOSE_OFFSET)) {
                    wm_destroy_window(win);
                } else if (wm_title_button_hit(win, mx, my, GUI_TITLE_MAXIMIZE_OFFSET)) {
                    if (win->maximized) {
                        if (wm_apply_geometry(win, win->saved_x, win->saved_y,
                                              win->saved_w, win->saved_h))
                            win->maximized = false;
                    } else {
                        win->saved_x = win->x;
                        win->saved_y = win->y;
                        win->saved_w = win->width;
                        win->saved_h = win->height;
                        int work_y = GUI_TOP_BAR_HEIGHT + TITLEBAR_HEIGHT;
                        int work_h = GUI_WINDOW_BOTTOM_LIMIT(fb_get_height()) - work_y;
                        if (wm_apply_geometry(win, 0, work_y, fb_get_width(), work_h))
                            win->maximized = true;
                    }
                }
                /* All remaining titlebar space is one predictable drag zone. */
                else {
                    if (win->maximized) {
                        int restore_w = win->saved_w;
                        int restore_h = win->saved_h;
                        int restore_x = mx - (restore_w / 2);
                        int restore_y = my;
                        if (wm_apply_geometry(win, restore_x, restore_y,
                                              restore_w, restore_h))
                            win->maximized = false;
                    }
                    win->dragging = true;
                    win->drag_offset_x = mx - win->x;
                    win->drag_offset_y = my - win->y;
                    kprintf("[WM] drag start id=%d win=(%d,%d) cursor=(%d,%d)\n",
                            win->id, win->x, win->y, mx, my);
                }
                handled_mouse = true;
                break;
            }

            // Check window body (for both hover and click)
            if (mx >= win->x && mx < win->x + win->width &&
                my >= win->y && my < win->y + win->height) {
                if (left_clicked) wm_focus_window(win);
                if (win->on_mouse) {
                    bool was_redraw = win->needs_redraw;
                    win->on_mouse(win, mx - win->x, my - win->y, left_clicked || left_pressed, right_clicked);
                    if (!was_redraw && win->needs_redraw) {
                        dirty_rect_add(win->x, win->y, win->width, win->height);
                    }
                }
                handled_mouse = true;
                break;
            }
        }
    }

    // Call on_draw for all visible windows into their private buffers
    for (int i = 0; i < window_count; i++) {
        struct window *win = &windows[z_order[i]];
        if (!win->visible || win->minimized) continue;
        
        if (win->on_tick) {
            win->on_tick(win);
        }
        
        if (win->on_draw && win->needs_redraw) {
            win->needs_redraw = false;
            
            /* Update surface context transform to map window coordinates to screen (Disabled, we now do this in wm_render) */
            // win->surface.context.transform.m[0][2] = win->x;
            // win->surface.context.transform.m[1][2] = win->y;
            
            render_queue_clear(&win->surface.queue);
            
            gapi_set_current_context(&win->surface.context);
            if (win->content_buffer) {
                fb_set_base_target(win->content_buffer, win->width, win->height, win->width * 4);
            }
            win->on_draw(win);
            fb_set_base_target(NULL, 0, 0, 0);
            gapi_set_current_context(NULL);
            
            dirty_rect_add(win->x - 5, win->y - TITLEBAR_HEIGHT - 5, win->width + 10, win->height + TITLEBAR_HEIGHT + 10);
        }
    }
    
    /* ── Selection: click, Ctrl+click toggle, rubber band on the desktop ── */
    {
        bool ctrl = keyboard_ctrl_pressed();
        bool press = left_pressed && !g_selection_prev_left;
        bool release = !left_pressed && g_selection_prev_left;
        g_selection_prev_left = left_pressed;

        if (press) {
            struct window *hit = wm_window_hit(mx, my);
            if (hit) {
                if (g_band_active) { wm_band_repaint(); g_band_active = false; }
                wm_select_window(hit, ctrl);
            } else {
                /* Background click: clear (unless additive) and start a band.
                 * Ignore the top bar and the dock so those stay clickable. */
                int sh = fb_get_height();
                if (my > GUI_TOP_BAR_HEIGHT && my < sh - GUI_DOCK_RESERVED_BOTTOM) {
                    if (!ctrl) wm_clear_selection();
                    g_band_active = true;
                    g_band_x0 = g_band_x1 = mx;
                    g_band_y0 = g_band_y1 = my;
                }
            }
        }

        if (g_band_active) {
            wm_band_repaint();              /* erase the previous band */
            g_band_x1 = mx;
            g_band_y1 = my;
            wm_band_repaint();              /* repaint at the new position */

            if (release) {
                int bx, by, bw, bh;
                wm_selection_band(&bx, &by, &bw, &bh);
                int sel = 0;
                for (int i = 0; i < window_count; i++) {
                    struct window *w = &windows[i];
                    if (!w->id || !w->visible || w->minimized) continue;
                    int fx, fy, fw, fh;
                    wm_frame_rect(w, &fx, &fy, &fw, &fh);
                    if (wm_rects_intersect(bx, by, bw, bh, fx, fy, fw, fh)) {
                        wm_set_selected(w, true);
                        sel++;
                    }
                }
                g_band_active = false;
                wm_band_repaint();
                kprintf("[WM] band select: %d window(s)\n", sel);
            }
        }
    }

    return handled_mouse;
}

void wm_render(void) {
    for (int i = 0; i < window_count; i++) {
        struct window *win = &windows[z_order[i]];
        if (!win->visible || win->minimized) continue;

        // Bounding box culling: Check if window intersects the current dirty rectangle!
        if (!fb_intersects_clip(win->x - 10, win->y - TITLEBAR_HEIGHT - 10, 
                                win->width + 20, win->height + TITLEBAR_HEIGHT + 20)) {
            continue;
        }

        // Glass window base styling
        if (!win->maximized && !win->frameless && wm_enable_shadows) {
            gfx_draw_rounded_rect_filled(win->x + 4, win->y - TITLEBAR_HEIGHT + 4, 
                                         win->width, win->height + TITLEBAR_HEIGHT, 16, 0x60000000);
        }

        // Window Base (Glassmorphism + Border)
        if (!win->frameless) {
            if (win->maximized) {
                fb_fill_rect(win->x, win->y - TITLEBAR_HEIGHT, win->width, win->height + TITLEBAR_HEIGHT, 0xFF0D1826);
                fb_draw_line(win->x, win->y - 1, win->x + win->width - 1, win->y - 1, 0x1AFFFFFF);
            } else {
                // Main Glass Panel (Titlebar + Body)
                gfx_draw_glass_panel(win->x, win->y - TITLEBAR_HEIGHT, win->width, win->height + TITLEBAR_HEIGHT, 16, 
                                     0xFFFFFF, 0x33FFFFFF, 0x1A); // 0x1A ~ 10% opacity white
                // Titlebar Separator (Soft line)
                fb_draw_line(win->x, win->y - 1, win->x + win->width - 1, win->y - 1, 0x1AFFFFFF);
            }

            // Title text (Modern glowing text for focused window)
            fb_draw_string_transparent(win->x + 16, win->y - 20, win->title, win->focused ? 0xFFFFFFFF : 0xFFA0B4C8);

            // Geometric System Buttons (Right Aligned)
            int cy = win->y - (TITLEBAR_HEIGHT / 2);
            int right_edge = win->x + win->width;

            /* Three controls only: glyph centers and pointer targets share the
             * offsets in gui_policy.h.  There is no decorative fourth control. */
            fb_draw_line(right_edge - GUI_TITLE_MINIMIZE_OFFSET - 6, cy + 5,
                         right_edge - GUI_TITLE_MINIMIZE_OFFSET + 6, cy + 5, 0xFF1E293B);
            fb_draw_line(right_edge - GUI_TITLE_MINIMIZE_OFFSET - 6, cy + 6,
                         right_edge - GUI_TITLE_MINIMIZE_OFFSET + 6, cy + 6, 0xFF1E293B);
            gfx_draw_triangle_up(right_edge - GUI_TITLE_CLOSE_OFFSET, cy,
                                 0xFFF87171, 0xFF7F1D1D);
            gfx_draw_triangle_down(right_edge - GUI_TITLE_MAXIMIZE_OFFSET, cy,
                                   0xFFFACC15, 0xFF713F12);
        }

        // Window Body is now in win->surface.queue. We append its commands to the global queue!
        if (win->content_buffer) {
            RenderCommand *cmd = render_queue_push(&g_default_render_queue);
            if (cmd) {
                cmd->opcode = RENDER_OP_DRAW_IMAGE;
                cmd->image.x = win->x;
                cmd->image.y = win->y;
                cmd->image.w = win->width;
                cmd->image.h = win->height;
                cmd->image.pixels = win->content_buffer;
            }
        }
        
        if (win->surface.queue.head) {
            RenderQueueChunk *src_curr = win->surface.queue.head;
            while (src_curr) {
                for (int c = 0; c < src_curr->count; c++) {
                    RenderCommand *cmd = render_queue_push(&g_default_render_queue);
                    if (cmd) {
                        *cmd = src_curr->commands[c];
                        switch (cmd->opcode) {
                            case RENDER_OP_FILL_RECT:
                            case RENDER_OP_DRAW_RECT:
                                cmd->rect.x += win->x;
                                cmd->rect.y += win->y;
                                break;
                            case RENDER_OP_DRAW_LINE:
                                cmd->line.x0 += win->x;
                                cmd->line.y0 += win->y;
                                cmd->line.x1 += win->x;
                                cmd->line.y1 += win->y;
                                break;
                            case RENDER_OP_DRAW_STRING:
                            case RENDER_OP_DRAW_STRING_TRANS:
                                cmd->text.x += win->x;
                                cmd->text.y += win->y;
                                break;
                            case RENDER_OP_DRAW_IMAGE:
                                cmd->image.x += win->x;
                                cmd->image.y += win->y;
                                break;
                        }
                    }
                }
                src_curr = src_curr->next;
            }
        }

        // Draw Ultra-Smooth Anti-Aliased Window Border (Glass style)
        if (!win->maximized && !win->frameless) {
            color_t glass_border = win->focused ? 0x4DFFFFFF : 0x26FFFFFF; // 30% vs 15% white
            gfx_draw_rounded_rect(win->x, win->y - TITLEBAR_HEIGHT, win->width, win->height + TITLEBAR_HEIGHT, 16, glass_border);
            if (win->focused) {
                // Subtle inner reflection
                gfx_draw_rounded_rect(win->x + 1, win->y - TITLEBAR_HEIGHT + 1, win->width - 2, win->height + TITLEBAR_HEIGHT - 2, 15, 0x1AFFFFFF);
            }
        }
    }

    /* Selection outline + rubber band sit above every window. */
    wm_render_selection();
}
