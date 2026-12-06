/*
 * Zarqaa OS 0.1 - Settings Application (Creative Modern Redesign)
 * Creator: Abdelhak Chabbi
 *
 * A modern, tabbed settings application with a beautiful 
 * dark glassmorphic UI, real subsystem panels, sound controls,
 * network configuration, and live desktop simulator.
 */

#include "desktop/window_manager.h"
#include "desktop/desktop.h"
#include "kernel/heap.h"
#include "gui/graphics.h"
#include "gui/wallpaper.h"
#include "gui/wallpaper_thumbnails.h"
#include "graphics/graphics_api.h"
#include "drivers/framebuffer.h"
#include "drivers/font.h"
#include "drivers/audio.h"
#include "drivers/network.h"
#include "filesystem/vfs.h"
#include "zarqaa/string.h"

extern void zsr_set_night_light(bool on);

#define TAB_APPEARANCE 0
#define TAB_DISPLAYS   1
#define TAB_SOUND      2
#define TAB_NETWORK    3
#define TAB_POWER      4
#define TAB_ABOUT      5
#define NUM_TABS 6

struct settings_state {
    int active_tab;
    int hover_tab;
    
    /* Displays state */
    bool adjust_tv;
    bool hover_adjust_tv;
    int scale_index; // 0=100%, 1=200%, 2=300%, 3=400%
    int hover_scale; // -1 to 3
    bool fractional_scale;
    bool hover_fractional;
    bool night_light;
    bool hover_night_light;

    /* Appearance state */
    int selected_wallpaper_idx;
    int hover_wallpaper_idx;
    bool hover_apply_btn;
    bool applied_toast;
    bool apply_failed;
    int toast_ticks;

    /* Sound state */
    int volume; // 0-100
    bool is_muted;
    bool hover_mute;
    bool hover_test_sound;

    /* Power state */
    int power_profile; // 0=High Perf, 1=Balanced, 2=Power Saver
    bool hover_power_mode;
    bool screen_dimming;
    bool hover_screen_dimming;
    int suspend_index;
    bool hover_suspend;
    bool hover_reboot;
    bool hover_shutdown;

    /* Network state */
    bool hover_renew_dhcp;
    bool renew_pending;
    int renew_pending_ticks;
    int renew_feedback_ticks;
    bool renew_feedback_ok;

    /* About state */
    bool hover_storage_btn;

    /* Mouse edge trigger */
    bool prev_left;

    /* Repeating UI refresh (toast, live network/FPS readouts) */
    uint32_t ticks;
};

/* Preferences survive closing/reopening the app (actual hardware effects are
 * applied by the subsystem each control talks to). */
static int g_scale_index = 0;
static bool g_adjust_tv = false;
static bool g_night_light = false;
static int g_power_profile = 0;
static bool g_screen_dimming = false;
static int g_suspend_index = 0;
static int g_selected_wallpaper = 0;

// Colors from QuantumPeak + GNOME inspired Dark Mode
#define BG_MAIN        0xFF0D141C
#define BG_SIDEBAR     0xFF121B26
#define BG_PANEL       0xFF1A2636
#define BORDER_PANEL   0xFF2A3A4C
#define COLOR_TEXT     0xFFFFFFFF
#define COLOR_MUTED    0xFF8098B3
#define COLOR_CYAN     0xFF00E5FF
#define COLOR_SETTINGS_ACCENT 0xFF1E3A5F

static void draw_toggle(int x, int y, bool state, bool hover) {
    color_t bg = state ? COLOR_CYAN : 0xFF2A3A4C;
    if (hover) bg = gfx_alpha_blend(0xFFFFFFFF, bg, 30);
    
    gfx_draw_rounded_rect_filled(x, y, 40, 20, 10, bg);
    int knob_x = state ? x + 22 : x + 2;
    gfx_draw_circle_filled(knob_x + 8, y + 10, 8, COLOR_TEXT);
}

/* Center a button's label using real font metrics so the text never sticks to
 * one edge on differently-sized buttons. */
static void draw_centered_label(int btn_x, int btn_y, int btn_w, int btn_h,
                                const char *text, color_t color) {
    if (!text) return;
    int text_w = fb_text_width(text);
    int text_x = btn_x + (btn_w - text_w) / 2;
    int text_y = btn_y + (btn_h - 16) / 2;
    if (text_x < btn_x) text_x = btn_x;
    fb_draw_string_transparent(text_x, text_y, text, color);
}

/* Helper to render scaled thumbnail directly into window buffer */
static void draw_thumb_scaled(struct window *win, int sx, int sy, int sw, int sh, const uint32_t *pixels, int tw, int th) {
    if (!pixels || tw <= 0 || th <= 0 || sw <= 0 || sh <= 0) return;
    int max_w = win->width;
    int max_h = win->height;

    for (int y = 0; y < sh; y++) {
        int py = sy + y;
        if (py < 0 || py >= max_h) continue;
        int src_y = (y * th) / sh;
        if (src_y >= th) src_y = th - 1;
        const uint32_t *src_row = pixels + src_y * tw;

        for (int x = 0; x < sw; x++) {
            int px = sx + x;
            if (px < 0 || px >= max_w) continue;
            int src_x = (x * tw) / sw;
            if (src_x >= tw) src_x = tw - 1;
            fb_putpixel(px, py, src_row[src_x]);
        }
    }
}

/* The gallery ships 96x54 previews; scale one smoothly to the framebuffer size
 * when the full-resolution wallpaper file is not present in the VFS. */
static uint32_t *upscale_wallpaper_bilinear(const uint32_t *src, int sw, int sh,
                                            int dw, int dh) {
    if (!src || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return NULL;

    size_t bytes = (size_t)dw * (size_t)dh * sizeof(uint32_t);
    uint32_t *dst = (uint32_t *)kmalloc(bytes);
    if (!dst) return NULL;

    for (int y = 0; y < dh; y++) {
        int fy = (int)(((uint64_t)y * sh * 256) / dh);
        int y0 = fy >> 8;
        int ty = fy & 255;
        int y1 = (y0 + 1 < sh) ? y0 + 1 : y0;
        const uint32_t *row0 = src + (size_t)y0 * sw;
        const uint32_t *row1 = src + (size_t)y1 * sw;
        uint32_t *out = dst + (size_t)y * dw;

        for (int x = 0; x < dw; x++) {
            int fx = (int)(((uint64_t)x * sw * 256) / dw);
            int x0 = fx >> 8;
            int tx = fx & 255;
            int x1 = (x0 + 1 < sw) ? x0 + 1 : x0;

            uint32_t c00 = row0[x0];
            uint32_t c10 = row0[x1];
            uint32_t c01 = row1[x0];
            uint32_t c11 = row1[x1];

            int w00 = (256 - tx) * (256 - ty);
            int w10 = tx * (256 - ty);
            int w01 = (256 - tx) * ty;
            int w11 = tx * ty;

            int r = (((c00 >> 16) & 255) * w00 + ((c10 >> 16) & 255) * w10 +
                     ((c01 >> 16) & 255) * w01 + ((c11 >> 16) & 255) * w11) >> 16;
            int g = (((c00 >> 8) & 255) * w00 + ((c10 >> 8) & 255) * w10 +
                     ((c01 >> 8) & 255) * w01 + ((c11 >> 8) & 255) * w11) >> 16;
            int b = ((c00 & 255) * w00 + (c10 & 255) * w10 +
                     (c01 & 255) * w01 + (c11 & 255) * w11) >> 16;

            out[x] = 0xFF000000 | (uint32_t)(r << 16) |
                     (uint32_t)(g << 8) | (uint32_t)b;
        }
    }
    return dst;
}

static bool apply_wallpaper_entry(int index) {
    const struct wallpaper_info *info = wallpaper_get_info(index);
    if (!info) return false;

    if (index == 0) {
        return desktop_set_wallpaper_pixels(wallpaper, WALLPAPER_WIDTH,
                                            WALLPAPER_HEIGHT);
    }

    if (info->path && vfs_resolve_path(info->path)) {
        if (desktop_set_wallpaper_file(info->path)) return true;
    }

    if (info->thumb_pixels && info->thumb_w > 0 && info->thumb_h > 0) {
        int w = fb_get_width();
        int h = fb_get_height();
        uint32_t *scaled = upscale_wallpaper_bilinear(
            info->thumb_pixels, info->thumb_w, info->thumb_h, w, h);
        if (scaled) {
            bool ok = desktop_set_wallpaper_pixels(scaled, w, h);
            kfree(scaled);
            if (ok) return true;
        }
        return desktop_set_wallpaper_pixels(info->thumb_pixels,
                                            info->thumb_w, info->thumb_h);
    }
    return false;
}

/* ══════════════════════════════════════════════════════════
 *  Appearance & Wallpaper Tab
 * ══════════════════════════════════════════════════════════ */

static void draw_appearance_tab(struct window *win, struct settings_state *state, int cx, int cy, int cw, int ch) {
    (void)ch;

    // Header Title
    fb_draw_string_transparent(cx + 20, cy + 12, "Appearance & Wallpaper", COLOR_TEXT);
    fb_draw_string_transparent(cx + 20, cy + 28, "Live interactive desktop simulator & background gallery", COLOR_MUTED);

    // 1. Live Desktop Simulator Monitor
    int mon_w = 230;
    int mon_h = 130;
    int mon_x = cx + (cw - mon_w) / 2;
    int mon_y = cy + 46;

    // Monitor Outer Glass Bezel
    gfx_draw_rounded_rect_filled(mon_x - 6, mon_y - 6, mon_w + 12, mon_h + 12, 10, 0xFF182230);
    gfx_draw_rounded_rect(mon_x - 6, mon_y - 6, mon_w + 12, mon_h + 12, 10, 0xFF2A3D54);

    // Monitor Stand
    int stand_w = 40;
    int stand_h = 12;
    int stand_x = mon_x + (mon_w - stand_w) / 2;
    int stand_y = mon_y + mon_h + 6;
    gfx_draw_rounded_rect_filled(stand_x, stand_y, stand_w, stand_h, 3, 0xFF141D28);
    gfx_draw_rounded_rect_filled(stand_x - 16, stand_y + stand_h - 2, stand_w + 32, 4, 2, 0xFF1C2836);

    // Screen Area (Inside Bezel)
    int scr_x = mon_x;
    int scr_y = mon_y;

    int preview_idx = state->selected_wallpaper_idx;
    if (state->hover_wallpaper_idx >= 0) {
        preview_idx = state->hover_wallpaper_idx;
    }

    const struct wallpaper_info *info = wallpaper_get_info(preview_idx);
    if (info && info->thumb_pixels) {
        draw_thumb_scaled(win, scr_x, scr_y, mon_w, mon_h, info->thumb_pixels, info->thumb_w, info->thumb_h);
    } else {
        fb_fill_rect(scr_x, scr_y, mon_w, mon_h, 0xFF0D141C);
    }

    // Mini Desktop Elements inside Simulator
    fb_fill_rect(scr_x, scr_y, mon_w, 8, 0x99000000);
    fb_fill_rect(scr_x + 5, scr_y + 2, 4, 4, COLOR_CYAN);
    fb_fill_rect(scr_x + mon_w - 20, scr_y + 2, 15, 4, 0xAAFFFFFF);

    // Mini Window
    int win_w = 90, win_h = 55;
    int win_x = scr_x + 25, win_y = scr_y + 20;
    gfx_draw_glass_panel(win_x, win_y, win_w, win_h, 4, 0xCC0D141C, 0xEE1E3A5F, 220);
    fb_fill_rect(win_x, win_y, win_w, 8, 0xFF121B26);
    fb_fill_rect(win_x + 4, win_y + 2, 3, 3, 0xFFFA5C5C);
    fb_fill_rect(win_x + 9, win_y + 2, 3, 3, 0xFFFABC5C);
    fb_fill_rect(win_x + 14, win_y + 2, 3, 3, 0xFF5CFA92);

    // Mini Dock
    int dock_w = 80, dock_h = 10;
    int dock_x = scr_x + (mon_w - dock_w) / 2;
    int dock_y = scr_y + mon_h - dock_h - 3;
    gfx_draw_rounded_rect_filled(dock_x, dock_y, dock_w, dock_h, 5, 0xCC000000);
    for (int i = 0; i < 5; i++) {
        gfx_draw_circle_filled(dock_x + 8 + i * 16, dock_y + 5, 3, 0xFF38BDF8);
    }

    // "Apply Wallpaper" Button
    int btn_w = 200;
    int btn_h = 28;
    int btn_x = cx + (cw - btn_w) / 2;
    int btn_y = stand_y + stand_h + 8;

    color_t btn_bg = state->applied_toast ? 0xFF15803D :
                     (state->apply_failed ? 0xFF7F1D1D :
                     (state->hover_apply_btn ? 0xFF0E7490 : COLOR_CYAN));
    color_t btn_fg = state->applied_toast ? 0xFF86EFAC :
                     (state->apply_failed ? 0xFFFCA5A5 :
                     (state->hover_apply_btn ? 0xFFFFFFFF : 0xFF000000));

    gfx_draw_rounded_rect_filled(btn_x, btn_y, btn_w, btn_h, 8, btn_bg);
    gfx_draw_rounded_rect(btn_x, btn_y, btn_w, btn_h, 8, 0xFF2A3D54);

    const char *btn_text = state->applied_toast ? "[ Desktop Applied! ]" :
                           (state->apply_failed ? "[ Wallpaper Unavailable ]" :
                            "Apply as Wallpaper");
    draw_centered_label(btn_x, btn_y, btn_w, btn_h, btn_text, btn_fg);

    // 2. Wallpaper Grid Gallery
    int gal_y = btn_y + btn_h + 12;
    fb_draw_string_transparent(cx + 20, gal_y, "Wallpaper Gallery", COLOR_TEXT);
    fb_draw_string_transparent(cx + 20, gal_y + 14, "Choose from high-definition system backgrounds", COLOR_MUTED);

    int grid_y = gal_y + 42;
    int cols = 4;
    int card_w = 120;
    int card_h = 68;
    int gap_x = (cw - 40 - cols * card_w) / (cols - 1);
    int gap_y = 8;

    int total_wps = wallpaper_get_count();
    for (int i = 0; i < total_wps; i++) {
        int col = i % cols;
        int row = i / cols;
        int x = cx + 20 + col * (card_w + gap_x);
        int y = grid_y + row * (card_h + gap_y);

        bool is_selected = (state->selected_wallpaper_idx == i);
        bool is_hover = (state->hover_wallpaper_idx == i);

        color_t border_col = is_selected ? COLOR_CYAN : (is_hover ? 0xFF4A6572 : BORDER_PANEL);
        gfx_draw_rounded_rect_filled(x, y, card_w, card_h, 6, BG_PANEL);
        gfx_draw_rounded_rect(x, y, card_w, card_h, 6, border_col);

        const struct wallpaper_info *item = wallpaper_get_info(i);
        if (item && item->thumb_pixels) {
            draw_thumb_scaled(win, x + 3, y + 3, card_w - 6, 40, item->thumb_pixels, item->thumb_w, item->thumb_h);
        }

        if (item) {
            color_t title_color = is_selected ? COLOR_CYAN : (is_hover ? COLOR_TEXT : COLOR_MUTED);
            fb_draw_string_transparent(x + 6, y + 49, item->title, title_color);
        }
    }
}

/* ══════════════════════════════════════════════════════════
 *  Displays Tab
 * ══════════════════════════════════════════════════════════ */

static void draw_displays_tab(struct window *win, struct settings_state *state, int cx, int cy, int cw, int ch) {
    (void)win; (void)ch;
    fb_draw_string_transparent(cx + 20, cy + 20, "Displays & Graphics", COLOR_TEXT);
    fb_draw_string_transparent(cx + 20, cy + 36, "Monitor resolution, scaling, and visual settings", COLOR_MUTED);

    int px = cx + 20;
    int py = cy + 65;
    int pw = cw - 40;

    gfx_draw_rounded_rect_filled(px, py, pw, 230, 12, BG_PANEL);
    gfx_draw_rounded_rect(px, py, pw, 230, 12, BORDER_PANEL);

    // Primary Display Badge
    fb_draw_string_transparent(px + 20, py + 16, "Primary Display", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 140, py + 16, "VirtIO GPU (Built-in)", COLOR_MUTED);
    fb_draw_line(px + 20, py + 38, px + pw - 20, py + 38, BORDER_PANEL);

    // Resolution Readout
    fb_draw_string_transparent(px + 20, py + 52, "Display Resolution", COLOR_TEXT);
    char res_buf[48];
    snprintf(res_buf, sizeof(res_buf), "%d x %d (16:9)", fb_get_width(), fb_get_height());
    fb_draw_string_transparent(px + pw - 170, py + 52, res_buf, COLOR_CYAN);
    fb_draw_line(px + 20, py + 74, px + pw - 20, py + 74, BORDER_PANEL);

    // Refresh Rate & VSync
    fb_draw_string_transparent(px + 20, py + 88, "Refresh Rate & VSync", COLOR_TEXT);
    extern bool fb_get_vsync(void);
    fb_draw_string_transparent(px + pw - 170, py + 88, fb_get_vsync() ? "60.00 Hz (VSync ON)" : "60.00 Hz", COLOR_CYAN);
    fb_draw_line(px + 20, py + 110, px + pw - 20, py + 110, BORDER_PANEL);

    // UI Scaling
    fb_draw_string_transparent(px + 20, py + 126, "Desktop Scale", COLOR_TEXT);
    int seg_w = 200;
    int seg_x = px + pw - seg_w - 20;
    int seg_y = py + 120;
    gfx_draw_rounded_rect_filled(seg_x, seg_y, seg_w, 26, 6, 0xFF121B26);
    const char *scales[] = {"100%", "125%", "150%", "200%"};
    for (int i = 0; i < 4; i++) {
        int item_x = seg_x + i * (seg_w / 4);
        if (state->scale_index == i) {
            gfx_draw_rounded_rect_filled(item_x, seg_y, seg_w / 4, 26, 6, COLOR_CYAN);
            fb_draw_string_transparent(item_x + 8, seg_y + 5, scales[i], 0xFF000000);
        } else {
            if (state->hover_scale == i) {
                gfx_draw_rounded_rect_filled(item_x, seg_y, seg_w / 4, 26, 6, 0xFF2A3A4C);
            }
            fb_draw_string_transparent(item_x + 8, seg_y + 5, scales[i], COLOR_TEXT);
        }
    }
    fb_draw_line(px + 20, py + 154, px + pw - 20, py + 154, BORDER_PANEL);

    // Adjust for TV / Safe Area
    fb_draw_string_transparent(px + 20, py + 170, "Overscan Safe Area", COLOR_TEXT);
    draw_toggle(px + pw - 60, py + 165, state->adjust_tv, state->hover_adjust_tv);
    fb_draw_line(px + 20, py + 194, px + pw - 20, py + 194, BORDER_PANEL);

    // Night Light
    fb_draw_string_transparent(px + 20, py + 204, "Warm Night Light Filter", COLOR_TEXT);
    draw_toggle(px + pw - 60, py + 200, state->night_light, state->hover_night_light);
}

/* ══════════════════════════════════════════════════════════
 *  Sound Tab
 * ══════════════════════════════════════════════════════════ */

extern void audio_play_freq(uint32_t freq);

static void draw_sound_tab(struct window *win, struct settings_state *state, int cx, int cy, int cw, int ch) {
    (void)win; (void)ch;
    fb_draw_string_transparent(cx + 20, cy + 20, "Sound & Audio", COLOR_TEXT);
    fb_draw_string_transparent(cx + 20, cy + 36, "Audio output device, volume levels, and alerts", COLOR_MUTED);

    int px = cx + 20;
    int py = cy + 65;
    int pw = cw - 40;

    gfx_draw_rounded_rect_filled(px, py, pw, 230, 12, BG_PANEL);
    gfx_draw_rounded_rect(px, py, pw, 230, 12, BORDER_PANEL);

    // Output Device
    fb_draw_string_transparent(px + 20, py + 16, "Output Device", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 240, py + 16, "AC'97 Stereo Audio Controller", COLOR_CYAN);
    fb_draw_line(px + 20, py + 38, px + pw - 20, py + 38, BORDER_PANEL);

    // Master Volume Slider
    fb_draw_string_transparent(px + 20, py + 56, "Master Volume", COLOR_TEXT);
    char vol_buf[16];
    snprintf(vol_buf, sizeof(vol_buf), "%d%%", state->volume);
    fb_draw_string_transparent(px + 140, py + 56, vol_buf, COLOR_CYAN);

    // Slider track
    int track_x = px + 200;
    int track_w = pw - 230;
    int track_y = py + 60;
    gfx_draw_rounded_rect_filled(track_x, track_y, track_w, 8, 4, 0xFF121B26);
    int fill_w = (state->volume * track_w) / 100;
    if (fill_w > 0) {
        gfx_draw_rounded_rect_filled(track_x, track_y, fill_w, 8, 4, state->is_muted ? 0xFF64748B : COLOR_CYAN);
    }
    int knob_cx = track_x + fill_w;
    gfx_draw_circle_filled(knob_cx, track_y + 4, 8, COLOR_TEXT);
    fb_draw_line(px + 20, py + 84, px + pw - 20, py + 84, BORDER_PANEL);

    // Mute Output
    fb_draw_string_transparent(px + 20, py + 102, "Mute All Audio Output", COLOR_TEXT);
    draw_toggle(px + pw - 60, py + 98, state->is_muted, state->hover_mute);
    fb_draw_line(px + 20, py + 128, px + pw - 20, py + 128, BORDER_PANEL);

    // Sample Rate
    fb_draw_string_transparent(px + 20, py + 144, "Sample Rate", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 200, py + 144, "44,100 Hz / 16-bit Stereo", COLOR_MUTED);
    fb_draw_line(px + 20, py + 170, px + pw - 20, py + 170, BORDER_PANEL);

    // Test Audio Chime Button
    int btn_w = 170;
    int btn_h = 30;
    int btn_x = px + 20;
    int btn_y = py + 184;
    gfx_draw_rounded_rect_filled(btn_x, btn_y, btn_w, btn_h, 8, state->hover_test_sound ? 0xFF0E7490 : 0xFF164E63);
    gfx_draw_rounded_rect(btn_x, btn_y, btn_w, btn_h, 8, 0xFF38BDF8);
    draw_centered_label(btn_x, btn_y, btn_w, btn_h, "[ Play Test Chime ]", 0xFFFFFFFF);
}

/* ══════════════════════════════════════════════════════════
 *  Network Tab
 * ══════════════════════════════════════════════════════════ */

static void draw_network_tab(struct window *win, struct settings_state *state, int cx, int cy, int cw, int ch) {
    (void)win; (void)ch;
    fb_draw_string_transparent(cx + 20, cy + 20, "Network & Internet", COLOR_TEXT);
    fb_draw_string_transparent(cx + 20, cy + 36, "Ethernet, TCP/IP stack configuration, and DNS", COLOR_MUTED);

    int px = cx + 20;
    int py = cy + 65;
    int pw = cw - 40;

    struct network_state *net = network_get_state();
    bool adapter = net && net->adapter_present;
    bool link = net && net->link_up;
    bool dhcp = net && net->dhcp_bound;

    const char *adapter_name = (adapter && net->adapter_name[0])
        ? net->adapter_name : "No wired Ethernet adapter";
    const char *status_text;
    color_t status_color;
    if (!adapter) {
        status_text = "Disconnected - no adapter";
        status_color = 0xFFF87171;
    } else if (!link) {
        status_text = "Disconnected - link down";
        status_color = 0xFFF87171;
    } else if (!dhcp) {
        status_text = "Link up - waiting for DHCP";
        status_color = 0xFFFACC15;
    } else {
        status_text = "Connected (DHCP bound)";
        status_color = 0xFF22C55E;
    }

    gfx_draw_rounded_rect_filled(px, py, pw, 270, 12, BG_PANEL);
    gfx_draw_rounded_rect(px, py, pw, 270, 12, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 16, "Network Adapter", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 280, py + 16, adapter_name, COLOR_CYAN);
    fb_draw_line(px + 20, py + 38, px + pw - 20, py + 38, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 52, "Connection Status", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 280, py + 52, status_text, status_color);
    fb_draw_line(px + 20, py + 74, px + pw - 20, py + 74, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 88, "IPv4 Address", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 140, py + 88,
                               dhcp ? net->ip_address : "0.0.0.0", COLOR_TEXT);
    fb_draw_line(px + 20, py + 110, px + pw - 20, py + 110, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 124, "Default Gateway", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 140, py + 124,
                               dhcp ? net->gateway : "0.0.0.0", COLOR_TEXT);
    fb_draw_line(px + 20, py + 146, px + pw - 20, py + 146, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 160, "Primary DNS Server", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 140, py + 160,
                               dhcp ? net->dns_address : "0.0.0.0", COLOR_TEXT);
    fb_draw_line(px + 20, py + 182, px + pw - 20, py + 182, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 196, "Hardware MAC Address", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 190, py + 196,
                               adapter ? net->mac_address : "--:--:--:--:--:--",
                               COLOR_MUTED);

    fb_draw_line(px + 20, py + 212, px + pw - 20, py + 212, BORDER_PANEL);

    int btn_w = pw - 40;
    int btn_h = 34;
    int btn_x = px + 20;
    int btn_y = py + 220;

    const char *btn_text = "[ Renew DHCP Lease ]";
    color_t btn_fill = state->hover_renew_dhcp ? 0xFF0E7490 : 0xFF164E63;
    color_t btn_border = 0xFF38BDF8;
    color_t btn_fg = 0xFFFFFFFF;

    if (state->renew_pending) {
        btn_text = "[ Renewing... ]";
        btn_fill = 0xFF0E7490;
        btn_border = 0xFF67E8F9;
    } else if (state->renew_feedback_ticks > 0) {
        if (state->renew_feedback_ok) {
            btn_text = "[ Lease Renewed ]";
            btn_fill = 0xFF15803D;
            btn_border = 0xFF22C55E;
        } else {
            btn_text = "[ Renewal Failed ]";
            btn_fill = 0xFF450A0A;
            btn_border = 0xFFF87171;
            btn_fg = 0xFFFCA5A5;
        }
    }

    gfx_draw_rounded_rect_filled(btn_x, btn_y, btn_w, btn_h, 8, btn_fill);
    gfx_draw_rounded_rect(btn_x, btn_y, btn_w, btn_h, 8, btn_border);
    draw_centered_label(btn_x, btn_y, btn_w, btn_h, btn_text, btn_fg);
}

/* ══════════════════════════════════════════════════════════
 *  Power Tab
 * ══════════════════════════════════════════════════════════ */

extern void outb(uint16_t port, uint8_t val);
extern void hlt(void);
extern void acpi_power_off(void);

static void draw_power_tab(struct window *win, struct settings_state *state, int cx, int cy, int cw, int ch) {
    (void)win; (void)ch;
    fb_draw_string_transparent(cx + 20, cy + 20, "Power Management", COLOR_TEXT);
    fb_draw_string_transparent(cx + 20, cy + 36, "Energy performance profiles, system sleep, and shutdown", COLOR_MUTED);

    int px = cx + 20;
    int py = cy + 65;
    int pw = cw - 40;

    gfx_draw_rounded_rect_filled(px, py, pw, 190, 12, BG_PANEL);
    gfx_draw_rounded_rect(px, py, pw, 190, 12, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 16, "Power Source", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 220, py + 16, "AC Line Power (Plugged in)", 0xFF22C55E);
    fb_draw_line(px + 20, py + 38, px + pw - 20, py + 38, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 52, "Power Mode", COLOR_TEXT);

    const char *pmodes[] = {"High", "Balanced", "Saver"};
    int seg_w = 100;
    int seg_x = px + pw - 320;
    int seg_y = py + 44;
    int seg_h = 26;
    gfx_draw_rounded_rect_filled(seg_x, seg_y, seg_w * 3, seg_h, 6, 0xFF121B26);
    for (int i = 0; i < 3; i++) {
        int item_x = seg_x + i * seg_w;
        if (state->power_profile == i) {
            gfx_draw_rounded_rect_filled(item_x, seg_y, seg_w, seg_h, 6, COLOR_CYAN);
            fb_draw_string_transparent(item_x + 12, seg_y + 5, pmodes[i], 0xFF000000);
        } else {
            if (state->hover_power_mode == i) {
                gfx_draw_rounded_rect_filled(item_x, seg_y, seg_w, seg_h, 6, 0xFF2A3A4C);
            }
            fb_draw_string_transparent(item_x + 12, seg_y + 5, pmodes[i], COLOR_TEXT);
        }
    }
    fb_draw_line(px + 20, py + 78, px + pw - 20, py + 78, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 92, "Automatic Screen Dimming", COLOR_TEXT);
    draw_toggle(px + pw - 60, py + 88, state->screen_dimming, state->hover_screen_dimming);
    fb_draw_line(px + 20, py + 114, px + pw - 20, py + 114, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 132, "Suspend when Inactive", COLOR_TEXT);
    const char *suspend_opts[] = {"Never", "5 minutes", "15 minutes", "30 minutes"};
    color_t suspend_color = state->hover_suspend ? COLOR_CYAN : COLOR_MUTED;
    fb_draw_string_transparent(px + pw - 170, py + 132,
                               suspend_opts[state->suspend_index % 4], suspend_color);

    // Power Actions
    int btn_w = 140;
    int btn_h = 32;
    int btn1_x = px + 20;
    int btn2_x = px + 180;
    int by = py + 205;

    gfx_draw_rounded_rect_filled(btn1_x, by, btn_w, btn_h, 8, state->hover_reboot ? 0xFF0E7490 : 0xFF1E3A5F);
    draw_centered_label(btn1_x, by, btn_w, btn_h, "[ Restart OS ]", 0xFFFFFFFF);

    gfx_draw_rounded_rect_filled(btn2_x, by, btn_w, btn_h, 8, state->hover_shutdown ? 0xFF991B1B : 0xFF450A0A);
    draw_centered_label(btn2_x, by, btn_w, btn_h, "[ Shut Down ]", 0xFFFCA5A5);
}

/* ══════════════════════════════════════════════════════════
 *  About Tab
 * ══════════════════════════════════════════════════════════ */

static void draw_about_tab(struct window *win, struct settings_state *state, int cx, int cy, int cw, int ch) {
    (void)win; (void)ch;
    extern uint32_t gui_get_fps(void);
    fb_draw_string_transparent(cx + 20, cy + 20, "About Zarqaa OS", COLOR_TEXT);
    fb_draw_string_transparent(cx + 20, cy + 36, "System identity, kernel version, and developer credits", COLOR_MUTED);

    int px = cx + 20;
    int py = cy + 65;
    int pw = cw - 40;

    gfx_draw_rounded_rect_filled(px, py, pw, 230, 12, BG_PANEL);
    gfx_draw_rounded_rect(px, py, pw, 230, 12, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 16, "Operating System", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 180, py + 16, "Zarqaa OS 0.1 (2026)", COLOR_CYAN);
    fb_draw_line(px + 20, py + 38, px + pw - 20, py + 38, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 52, "Architecture", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 180, py + 52, "x86_64 SMP (Multicore)", COLOR_TEXT);
    fb_draw_line(px + 20, py + 74, px + pw - 20, py + 74, BORDER_PANEL);

    char comp_buf[48];
    snprintf(comp_buf, sizeof(comp_buf), "ZSR Hybrid (%u FPS)", gui_get_fps());
    fb_draw_string_transparent(px + 20, py + 88, "Window Compositor", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 220, py + 88, comp_buf, COLOR_CYAN);
    fb_draw_line(px + 20, py + 110, px + pw - 20, py + 110, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 124, "Creator & Architect", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 180, py + 124, "Abdelhak Chabbi", COLOR_TEXT);
    fb_draw_line(px + 20, py + 146, px + pw - 20, py + 146, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 160, "License", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 180, py + 160, "Open Source (MIT / BSD)", 0xFF22C55E);
    fb_draw_line(px + 20, py + 182, px + pw - 20, py + 182, BORDER_PANEL);

    fb_draw_string_transparent(px + 20, py + 196, "Firmware & Loader", COLOR_TEXT);
    fb_draw_string_transparent(px + pw - 200, py + 196, "UEFI / Limine Boot Protocol", COLOR_MUTED);

    // Storage & Disks Diagnostics Shortcut Card
    int stor_y = py + 245;
    gfx_draw_rounded_rect_filled(px, stor_y, pw, 70, 10, BG_PANEL);
    gfx_draw_rounded_rect(px, stor_y, pw, 70, 10, BORDER_PANEL);
    fb_draw_string_transparent(px + 20, stor_y + 16, "Hardware Block Storage & Partitions", COLOR_TEXT);
    fb_draw_string_transparent(px + 20, stor_y + 34, "AHCI, IDE and mounted disks", COLOR_MUTED);

    int sbtn_w = 170;
    int sbtn_x = px + pw - sbtn_w - 20;
    int sbtn_y = stor_y + 18;
    gfx_draw_rounded_rect_filled(sbtn_x, sbtn_y, sbtn_w, 32, 6,
                                 state->hover_storage_btn ? 0xFF38BDF8 : COLOR_CYAN);
    draw_centered_label(sbtn_x, sbtn_y, sbtn_w, 32, "Storage Detector", 0xFF000000);
}

/* ══════════════════════════════════════════════════════════
 *  Main Window Dispatcher
 * ══════════════════════════════════════════════════════════ */


/* ══════════════════════════════════════════════════════════
 *  Sidebar Tab Modern Icons (Clean Geometric Vector Glyph Art)
 * ══════════════════════════════════════════════════════════ */

static void draw_icon_appearance(int x, int y, color_t color) {
    /* Wallpaper / image frame with a sun and mountain silhouette. */
    gfx_draw_rounded_rect(x + 1, y + 2, 14, 12, 2, color);
    gfx_draw_circle_filled(x + 10, y + 5, 2, color);
    fb_draw_line(x + 3, y + 12, x + 6, y + 8, color);
    fb_draw_line(x + 6, y + 8, x + 9, y + 11, color);
    fb_draw_line(x + 8, y + 12, x + 11, y + 8, color);
    fb_draw_line(x + 11, y + 8, x + 14, y + 12, color);
}

static void draw_icon_displays(int x, int y, color_t color) {
    /* Clean monitor outline with a centered stand. */
    gfx_draw_rounded_rect(x + 1, y + 2, 14, 10, 2, color);
    fb_fill_rect(x + 7, y + 12, 2, 3, color);
    fb_fill_rect(x + 4, y + 15, 9, 1, color);
}

static void draw_icon_sound(int x, int y, color_t color) {
    /* Speaker body plus two sound waves. */
    fb_fill_rect(x + 2, y + 6, 3, 4, color);
    fb_draw_line(x + 5, y + 6, x + 9, y + 2, color);
    fb_draw_line(x + 9, y + 2, x + 9, y + 14, color);
    fb_draw_line(x + 9, y + 14, x + 5, y + 10, color);
    fb_draw_line(x + 5, y + 10, x + 5, y + 6, color);
    fb_draw_line(x + 11, y + 5, x + 13, y + 8, color);
    fb_draw_line(x + 13, y + 8, x + 11, y + 11, color);
    fb_draw_line(x + 14, y + 3, x + 16, y + 8, color);
    fb_draw_line(x + 16, y + 8, x + 14, y + 13, color);
}

static void draw_icon_network(int x, int y, color_t color) {
    /* Wired network: globe with equator and meridian. */
    gfx_draw_circle(x + 8, y + 8, 7, color);
    fb_draw_line(x + 1, y + 8, x + 15, y + 8, color);
    fb_draw_line(x + 8, y + 1, x + 8, y + 15, color);
    fb_draw_line(x + 4, y + 3, x + 3, y + 8, color);
    fb_draw_line(x + 3, y + 8, x + 4, y + 13, color);
    fb_draw_line(x + 12, y + 3, x + 13, y + 8, color);
    fb_draw_line(x + 13, y + 8, x + 12, y + 13, color);
}

static void draw_icon_power(int x, int y, color_t color) {
    /* Battery outline, terminal and charge bars (monochrome). */
    gfx_draw_rounded_rect(x + 1, y + 4, 12, 8, 2, color);
    fb_fill_rect(x + 13, y + 6, 2, 4, color);
    fb_fill_rect(x + 4, y + 6, 3, 4, color);
    fb_fill_rect(x + 8, y + 6, 3, 4, color);
}

static void draw_icon_about(int x, int y, color_t color) {
    /* Information circle. */
    gfx_draw_circle(x + 8, y + 8, 7, color);
    fb_fill_rect(x + 7, y + 4, 2, 2, color);
    fb_fill_rect(x + 7, y + 7, 2, 5, color);
}

static void settings_on_draw(struct window *win) {
    struct settings_state *state = (struct settings_state *)win->user_data;
    if (!state) return;

    fb_set_render_target(win->content_buffer, win->width, win->height, win->width * 4);
    gapi_set_immediate(true);
    fb_fill_rect(0, 0, win->width, win->height, BG_MAIN);

    /* Sidebar Layout */
    int sidebar_w = 180;
    gfx_draw_glass_panel(0, 0, sidebar_w, win->height, 0, BG_SIDEBAR, BG_SIDEBAR, 240);

    /* Sidebar Title */
    fb_draw_string_transparent(20, 20, "Settings", COLOR_TEXT);

    /* Tabs */
    const char *tabs[] = {
        "Appearance", "Displays", "Sound", "Network", "Power", "About"
    };
    
    int tab_y = 60;
    for (int i = 0; i < NUM_TABS; i++) {
        color_t fg = COLOR_TEXT;
        color_t icon_fg = COLOR_CYAN;
        
        if (state->active_tab == i) {
            gfx_draw_rounded_rect_filled(10, tab_y - 8, sidebar_w - 20, 32, 16, COLOR_CYAN);
            fg = 0xFF000000;
            icon_fg = 0xFF000000;
        } else if (state->hover_tab == i) {
            gfx_draw_rounded_rect_filled(10, tab_y - 8, sidebar_w - 20, 32, 16, 0xFF2A3A4C);
            icon_fg = 0xFFFFFFFF;
        }
        
        int ix = 20;
        int iy = tab_y;
        switch (i) {
            case TAB_APPEARANCE: draw_icon_appearance(ix, iy, icon_fg); break;
            case TAB_DISPLAYS:   draw_icon_displays(ix, iy, icon_fg); break;
            case TAB_SOUND:      draw_icon_sound(ix, iy, icon_fg); break;
            case TAB_NETWORK:    draw_icon_network(ix, iy, icon_fg); break;
            case TAB_POWER:      draw_icon_power(ix, iy, icon_fg); break;
            case TAB_ABOUT:      draw_icon_about(ix, iy, icon_fg); break;
        }
        
        fb_draw_string_transparent(44, tab_y, tabs[i], fg);
        tab_y += 40;
    }

    /* Content Area */
    int cx = sidebar_w;
    int cy = 0;
    int cw = win->width - sidebar_w;
    int ch = win->height;

    switch (state->active_tab) {
        case TAB_APPEARANCE: draw_appearance_tab(win, state, cx, cy, cw, ch); break;
        case TAB_DISPLAYS:   draw_displays_tab(win, state, cx, cy, cw, ch); break;
        case TAB_SOUND:      draw_sound_tab(win, state, cx, cy, cw, ch); break;
        case TAB_NETWORK:    draw_network_tab(win, state, cx, cy, cw, ch); break;
        case TAB_POWER:      draw_power_tab(win, state, cx, cy, cw, ch); break;
        case TAB_ABOUT:      draw_about_tab(win, state, cx, cy, cw, ch); break;
    }

    fb_reset_render_target();
    gapi_set_immediate(false);
}

static void settings_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    (void)right;
    struct settings_state *state = (struct settings_state *)win->user_data;
    if (!state) return;
    bool needs_redraw = false;

    int sidebar_w = 180;
    
    /* Check Tab Hover/Click */
    int new_hover_tab = -1;
    if (mx >= 10 && mx <= sidebar_w - 10) {
        for (int i = 0; i < NUM_TABS; i++) {
            int ty = 60 + i * 40 - 8;
            if (my >= ty && my <= ty + 32) {
                new_hover_tab = i;
                if (left && !state->prev_left && state->active_tab != i) {
                    state->active_tab = i;
                    needs_redraw = true;
                }
                break;
            }
        }
    }
    
    if (state->hover_tab != new_hover_tab) {
        state->hover_tab = new_hover_tab;
        needs_redraw = true;
    }

    /* Content Area Interactions */
    int cx = sidebar_w;
    int cy = 0;
    int cw = win->width - sidebar_w;
    
    if (state->active_tab == TAB_APPEARANCE) {
        int btn_w = 200;
        int btn_h = 28;
        int btn_x = cx + (cw - btn_w) / 2;
        int btn_y = cy + 46 + 130 + 6 + 12 + 8;

        bool hover_btn = (mx >= btn_x && mx <= btn_x + btn_w && my >= btn_y && my <= btn_y + btn_h);
        if (state->hover_apply_btn != hover_btn) {
            state->hover_apply_btn = hover_btn;
            needs_redraw = true;
        }

        if (hover_btn && left && !state->prev_left) {
            bool ok = apply_wallpaper_entry(state->selected_wallpaper_idx);
            audio_play_click();
            state->applied_toast = ok;
            state->apply_failed = !ok;
            state->toast_ticks = ok ? 120 : 90;
            g_selected_wallpaper = state->selected_wallpaper_idx;
            needs_redraw = true;
        }

        // Gallery Grid Clicks
        int gal_y = btn_y + btn_h + 12;
        int grid_y = gal_y + 42;
        int cols = 4;
        int card_w = 120;
        int card_h = 68;
        int gap_x = (cw - 40 - cols * card_w) / (cols - 1);
        int gap_y = 8;
        int total_wps = wallpaper_get_count();

        int new_hover_wp = -1;
        for (int i = 0; i < total_wps; i++) {
            int col = i % cols;
            int row = i / cols;
            int x = cx + 20 + col * (card_w + gap_x);
            int y = grid_y + row * (card_h + gap_y);

            if (mx >= x && mx <= x + card_w && my >= y && my <= y + card_h) {
                new_hover_wp = i;
                if (left && !state->prev_left) {
                    state->selected_wallpaper_idx = i;
                    g_selected_wallpaper = i;
                    state->applied_toast = false;
                    state->apply_failed = false;
                    state->toast_ticks = 0;
                    audio_play_click();
                    needs_redraw = true;
                }
                break;
            }
        }
        if (state->hover_wallpaper_idx != new_hover_wp) {
            state->hover_wallpaper_idx = new_hover_wp;
            needs_redraw = true;
        }
    } else if (state->active_tab == TAB_DISPLAYS) {
        int px = cx + 20;
        int py = cy + 65;
        int pw = cw - 40;

        // Scale segments
        int seg_w = 200;
        int seg_x = px + pw - seg_w - 20;
        int seg_y = py + 120;
        int new_hover_scale = -1;
        for (int i = 0; i < 4; i++) {
            int item_x = seg_x + i * (seg_w / 4);
            if (mx >= item_x && mx <= item_x + seg_w / 4 &&
                my >= seg_y && my <= seg_y + 26) {
                new_hover_scale = i;
                if (left && !state->prev_left && state->scale_index != i) {
                    state->scale_index = i;
                    g_scale_index = i;
                    audio_play_click();
                    needs_redraw = true;
                }
                break;
            }
        }
        if (state->hover_scale != new_hover_scale) {
            state->hover_scale = new_hover_scale;
            needs_redraw = true;
        }

        // Overscan toggle (the whole row is a hit target)
        int toggle_x = px + pw - 60;
        bool hover_adjust = (mx >= px + 20 && mx <= toggle_x + 40 &&
                             my >= py + 160 && my <= py + 185);
        if (state->hover_adjust_tv != hover_adjust) {
            state->hover_adjust_tv = hover_adjust;
            needs_redraw = true;
        }
        if (hover_adjust && left && !state->prev_left) {
            state->adjust_tv = !state->adjust_tv;
            g_adjust_tv = state->adjust_tv;
            audio_play_click();
            needs_redraw = true;
        }

        // Night light toggle (whole row)
        bool hover_night = (mx >= px + 20 && mx <= toggle_x + 40 &&
                            my >= py + 195 && my <= py + 220);
        if (state->hover_night_light != hover_night) {
            state->hover_night_light = hover_night;
            needs_redraw = true;
        }
        if (hover_night && left && !state->prev_left) {
            state->night_light = !state->night_light;
            g_night_light = state->night_light;
            zsr_set_night_light(state->night_light);
            audio_play_click();
            needs_redraw = true;
        }
    } else if (state->active_tab == TAB_SOUND) {
        int px = cx + 20;
        int py = cy + 65;
        int pw = cw - 40;

        // Volume track drag
        int track_x = px + 200;
        int track_w = pw - 230;
        int track_y = py + 50;
        if (left && mx >= track_x && mx <= track_x + track_w && my >= track_y && my <= track_y + 24) {
            int new_vol = ((mx - track_x) * 100) / track_w;
            if (new_vol < 0) new_vol = 0;
            if (new_vol > 100) new_vol = 100;
            if (state->volume != new_vol) {
                state->volume = new_vol;
                audio_set_volume(state->volume);
                state->is_muted = audio_is_muted();
                needs_redraw = true;
            }
        }

        // Mute toggle (whole row)
        int mute_x = px + pw - 60;
        bool hover_m = (mx >= px + 20 && mx <= mute_x + 40 &&
                        my >= py + 94 && my <= py + 120);
        if (state->hover_mute != hover_m) {
            state->hover_mute = hover_m;
            needs_redraw = true;
        }
        if (hover_m && left && !state->prev_left) {
            audio_toggle_mute();
            state->is_muted = audio_is_muted();
            state->volume = audio_get_volume();
            needs_redraw = true;
        }

        // Test chime button
        int btn_x = px + 20;
        int btn_y = py + 184;
        bool hover_s = (mx >= btn_x && mx <= btn_x + 170 && my >= btn_y && my <= btn_y + 30);
        if (state->hover_test_sound != hover_s) {
            state->hover_test_sound = hover_s;
            needs_redraw = true;
        }
        if (hover_s && left && !state->prev_left) {
            audio_play_test_chime();
            needs_redraw = true;
        }
    } else if (state->active_tab == TAB_NETWORK) {
        int px = cx + 20;
        int py = cy + 65;
        int pw = cw - 40;
        int btn_w = pw - 40;
        int btn_x = px + 20;
        int btn_y = py + 220;
        bool hover_renew = (mx >= btn_x && mx <= btn_x + btn_w &&
                            my >= btn_y && my <= btn_y + 34);
        if (state->hover_renew_dhcp != hover_renew) {
            state->hover_renew_dhcp = hover_renew;
            needs_redraw = true;
        }
        if (hover_renew && left && !state->prev_left) {
            bool ok = network_renew_dhcp();
            state->renew_pending = ok;
            state->renew_pending_ticks = 300;
            state->renew_feedback_ticks = ok ? 0 : 120;
            state->renew_feedback_ok = false;
            audio_play_click();
            needs_redraw = true;
        }
    } else if (state->active_tab == TAB_POWER) {
        int px = cx + 20;
        int py = cy + 65;
        int pw = cw - 40;

        // Power mode segments
        int seg_w = 100;
        int seg_x = px + pw - 320;
        int seg_y = py + 44;
        int new_hover_mode = -1;
        for (int i = 0; i < 3; i++) {
            int item_x = seg_x + i * seg_w;
            if (mx >= item_x && mx <= item_x + seg_w &&
                my >= seg_y && my <= seg_y + 26) {
                new_hover_mode = i;
                if (left && !state->prev_left && state->power_profile != i) {
                    state->power_profile = i;
                    g_power_profile = i;
                    audio_play_click();
                    needs_redraw = true;
                }
                break;
            }
        }
        if (state->hover_power_mode != new_hover_mode) {
            state->hover_power_mode = new_hover_mode;
            needs_redraw = true;
        }

        // Automatic screen dimming toggle (whole row)
        int dim_x = px + pw - 60;
        bool hover_dim = (mx >= px + 20 && mx <= dim_x + 40 &&
                          my >= py + 84 && my <= py + 110);
        if (state->hover_screen_dimming != hover_dim) {
            state->hover_screen_dimming = hover_dim;
            needs_redraw = true;
        }
        if (hover_dim && left && !state->prev_left) {
            state->screen_dimming = !state->screen_dimming;
            g_screen_dimming = state->screen_dimming;
            audio_play_click();
            needs_redraw = true;
        }

        // Suspend timeout cycles through its options (whole row).
        bool hover_suspend = (mx >= px + 20 && mx <= px + pw - 20 &&
                              my >= py + 125 && my <= py + 152);
        if (state->hover_suspend != hover_suspend) {
            state->hover_suspend = hover_suspend;
            needs_redraw = true;
        }
        if (hover_suspend && left && !state->prev_left) {
            state->suspend_index = (state->suspend_index + 1) % 4;
            g_suspend_index = state->suspend_index;
            audio_play_click();
            needs_redraw = true;
        }

        // Power actions
        int by = py + 205;
        int btn1_x = px + 20;
        int btn2_x = px + 180;

        bool hover_r = (mx >= btn1_x && mx <= btn1_x + 140 && my >= by && my <= by + 32);
        bool hover_s = (mx >= btn2_x && mx <= btn2_x + 140 && my >= by && my <= by + 32);

        if (state->hover_reboot != hover_r || state->hover_shutdown != hover_s) {
            state->hover_reboot = hover_r;
            state->hover_shutdown = hover_s;
            needs_redraw = true;
        }

        if (hover_r && left && !state->prev_left) {
            outb(0x64, 0xFE);
            while(1) hlt();
        } else if (hover_s && left && !state->prev_left) {
            acpi_power_off();
        }
    } else if (state->active_tab == TAB_ABOUT) {
        int px = cx + 20;
        int py = cy + 65;
        int pw = cw - 40;
        int stor_y = py + 245;
        int sbtn_w = 170;
        int sbtn_x = px + pw - sbtn_w - 20;
        int sbtn_y = stor_y + 18;
        bool hover_storage = (mx >= sbtn_x && mx <= sbtn_x + sbtn_w &&
                              my >= sbtn_y && my <= sbtn_y + 32);
        if (state->hover_storage_btn != hover_storage) {
            state->hover_storage_btn = hover_storage;
            needs_redraw = true;
        }
        if (hover_storage && left && !state->prev_left) {
            audio_play_click();
            state->prev_left = left;
            desktop_launch_app(APP_STORAGE_DETECTOR);
            win->needs_redraw = true;
            return;
        }
    }

    state->prev_left = left;
    if (needs_redraw) {
        win->needs_redraw = true;
    }
}

static void settings_on_tick(struct window *win) {
    struct settings_state *state = (struct settings_state *)win->user_data;
    if (!state) return;

    state->ticks++;

    if (state->toast_ticks > 0) {
        state->toast_ticks--;
        if (state->toast_ticks == 0) {
            state->applied_toast = false;
            state->apply_failed = false;
            win->needs_redraw = true;
        }
    }

    if (state->renew_pending) {
        if (state->renew_pending_ticks > 0) state->renew_pending_ticks--;

        struct network_state *net = network_get_state();
        if (net && net->dhcp_bound && state->renew_pending_ticks < 270) {
            state->renew_pending = false;
            state->renew_feedback_ticks = 120;
            state->renew_feedback_ok = true;
            win->needs_redraw = true;
        } else if (state->renew_pending_ticks == 0) {
            state->renew_pending = false;
            state->renew_feedback_ticks = 120;
            state->renew_feedback_ok = false;
            win->needs_redraw = true;
        }
    } else if (state->renew_feedback_ticks > 0) {
        state->renew_feedback_ticks--;
        if (state->renew_feedback_ticks == 0) {
            win->needs_redraw = true;
        }
    }

    if (state->active_tab == TAB_NETWORK && (state->ticks % 60) == 0) {
        win->needs_redraw = true;
    }
    if (state->active_tab == TAB_ABOUT && (state->ticks % 30) == 0) {
        win->needs_redraw = true;
    }
}

static void settings_on_key(struct window *win, char c, uint8_t scancode) {
    struct settings_state *state = (struct settings_state *)win->user_data;
    if (!state) return;

    if (c == 27) { // Escape closes Settings
        wm_destroy_window(win);
        return;
    }

    if (scancode == 0x48 || scancode == 0x50) { // Up / Down cycles tabs
        int dir = (scancode == 0x48) ? -1 : 1;
        state->active_tab = (state->active_tab + dir + NUM_TABS) % NUM_TABS;
        state->hover_tab = -1;
        win->needs_redraw = true;
    }
}

static void settings_on_close(struct window *win) {
    if (win && win->user_data) {
        kfree(win->user_data);
        win->user_data = NULL;
    }
}

struct window *settings_open(void) {
    struct window *win = wm_create_window("Settings", 160, 70, 750, 520);
    if (!win) return NULL;

    struct settings_state *state = kcalloc(1, sizeof(struct settings_state));
    if (!state) {
        wm_destroy_window(win);
        return NULL;
    }

    state->active_tab = TAB_APPEARANCE;
    state->hover_tab = -1;
    state->hover_scale = -1;
    state->scale_index = g_scale_index;
    state->adjust_tv = g_adjust_tv;
    state->night_light = g_night_light;
    state->selected_wallpaper_idx = g_selected_wallpaper;
    state->hover_wallpaper_idx = -1;
    state->power_profile = g_power_profile;
    state->hover_power_mode = -1;
    state->screen_dimming = g_screen_dimming;
    state->suspend_index = g_suspend_index;
    state->volume = audio_get_volume();
    if (state->volume <= 0 && !audio_is_muted()) state->volume = 75;
    state->is_muted = audio_is_muted();
    zsr_set_night_light(g_night_light);

    win->user_data = state;
    win->on_draw = settings_on_draw;
    win->on_mouse = settings_on_mouse;
    win->on_key = settings_on_key;
    win->on_tick = settings_on_tick;
    win->on_close = settings_on_close;
    win->needs_redraw = true;
    
    return win;
}
