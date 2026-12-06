/*
 * Zarqaa OS 0.1 - Window Manager Header
 * Creator: Abdelhak Chabbi
 */

#ifndef DESKTOP_WINDOW_MANAGER_H
#define DESKTOP_WINDOW_MANAGER_H

#include "zarqaa/types.h"
#include "gui/surface.h"
#include "desktop/gui_policy.h"

#define MAX_WINDOWS 32
#define TITLEBAR_HEIGHT GUI_TITLEBAR_HEIGHT

struct window {
    int id;
    int app_id;
    char title[64];
    int x;
    int y;
    int width;
    int height;
    bool visible;
    bool minimized;
    bool maximized;
    bool focused;
    bool text_input;    /* focused app wants Ctrl+A/C/V/X/Z as editor keys */
    bool dragging;
    bool selected;      /* part of the current multi-window selection */
    bool needs_redraw;
    /* Renderer-maintained: content_buffer has alpha 255 everywhere, checked
     * after each marked repaint. Unmarked writes must stay opaque. */
    bool content_opaque;
    bool frameless;
    /* Optional sub-rectangle of the content that actually changed (window-local
     * coordinates). w/h == 0 means "whole window". Lets the GPU upload only the
     * changed rows instead of the full content buffer. */
    int dirty_x;
    int dirty_y;
    int dirty_w;   /* 0 = nothing pending, -1 = whole window, >0 = rect */
    int dirty_h;
    int drag_offset_x;
    int drag_offset_y;
    
    int saved_x;
    int saved_y;
    int saved_w;
    int saved_h;
    int snap_state;

    uint32_t *content_buffer;
    surface_t surface;

    /* Compositor frame cache: chrome + content, and the soft shadow separately.
     * Valid until the content, focus, hover or frame size changes. */
    uint32_t *frame_cache;
    uint32_t *shadow_cache;
    int frame_cache_w, frame_cache_h;
    int shadow_cache_w, shadow_cache_h;
    bool frame_cache_valid;
    bool shadow_cache_valid;
    bool frame_cache_focus;
    int  frame_cache_hover;     /* 0 none, else hovered control index + 1 */
    bool shadow_cache_focus;
    
    void (*on_draw)(struct window *win);
    void (*on_resize)(struct window *win, int w, int h);
    void (*on_key)(struct window *win, char key, uint8_t scancode);
    void (*on_mouse)(struct window *win, int mx, int my, bool left, bool right);
    void (*on_close)(struct window *win);
    void (*on_tick)(struct window *win);
    void *user_data;
    void *host;         /* app-host state (desktop/app_host.c), NULL when inline */
};

void wm_init(void);
struct window *wm_create_window(const char *title, int x, int y, int w, int h);
void wm_destroy_window(struct window *win);
bool wm_update(bool left_clicked);
void wm_render(void);
struct window *wm_get_focused(void);
struct window *wm_get_window_at_z(int index);
struct window *wm_focus_top_visible(void);
struct window *wm_find_window_by_title(const char *title);
void wm_focus_window(struct window *win);
int wm_get_window_count(void);
/* Mark a window-local rectangle as changed (union with any pending rect).
 * A zero/negative size marks the whole window dirty. */
void wm_invalidate_rect(struct window *win, int x, int y, int w, int h);

/* ── Multi-window selection ──
 * Click selects one window, Ctrl+click toggles, dragging on the desktop
 * background draws a rubber band that selects every window it touches.
 * Ctrl+A selects all, Ctrl+W closes them, Ctrl+M minimizes them, Esc clears. */
void wm_select_window(struct window *win, bool additive);
void wm_select_all(void);
void wm_clear_selection(void);
bool wm_is_selected(struct window *win);
int  wm_selected_count(void);
void wm_close_selected(void);
void wm_minimize_selected(void);
/* Current rubber-band rectangle in screen coordinates; false when inactive. */
bool wm_selection_band(int *x, int *y, int *w, int *h);
/* Rubber-band control for the live compositor (ZSR owns the input path). */
void wm_band_begin(int x, int y, bool additive);
void wm_band_update(int x, int y);
void wm_band_end(void);
/* Bumped whenever the selection/badge changes, so the renderer can repaint. */
int  wm_selection_generation(void);

extern bool wm_enable_shadows;

void wm_set_clipboard(const char *text);
const char *wm_get_clipboard(void);
bool wm_has_maximized_window(void);

#endif /* DESKTOP_WINDOW_MANAGER_H */
