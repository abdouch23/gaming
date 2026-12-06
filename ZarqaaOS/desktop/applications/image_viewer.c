/*
 * Zarqaa OS 0.1 - Modern Image Viewer & Gallery Showcase
 * Creator: Abdelhak Chabbi
 *
 * Supports viewing images with aspect-ratio preserving scaling, 1-click wallpaper setting,
 * previous/next cycling, and a built-in interactive wallpaper showcase grid.
 */

#include "desktop/window_manager.h"
#include "desktop/desktop.h"
#include "gui/graphics.h"
#include "drivers/framebuffer.h"
#include "kernel/heap.h"
#include "zarqaa/string.h"

extern uint32_t *gfx_load_image(const char *path, int *out_w, int *out_h);

#include "desktop/app_host.h"

struct iv_wp_req { uint32_t *px; int w, h; };

static void iv_wp_cb(void *p) {
    struct iv_wp_req *r = p;
    desktop_set_wallpaper_pixels(r->px, r->w, r->h);
    kfree(r->px);
    kfree(r);
}

/* Wallpaper state belongs to the compositor: hand it a private copy. */
static void iv_set_wallpaper(const uint32_t *pixels, int w, int h) {
    if (!app_host_on_task()) { desktop_set_wallpaper_pixels(pixels, w, h); return; }
    if (!pixels || w <= 0 || h <= 0) return;
    size_t bytes = (size_t)w * (size_t)h * 4;
    struct iv_wp_req *r = kmalloc(sizeof(*r));
    uint32_t *copy = kmalloc(bytes);
    if (!r || !copy) { if (r) kfree(r); if (copy) kfree(copy); return; }
    memcpy(copy, pixels, bytes);
    r->px = copy; r->w = w; r->h = h;
    if (!app_host_defer(iv_wp_cb, r)) { kfree(copy); kfree(r); }
}

static const char *g_gallery_wallpapers[] = {
    "/fat_root/wallpapers/aurora_peak.jpg",
    "/fat_root/wallpapers/cyber_dusk.jpg",
    "/fat_root/wallpapers/neon_oasis.jpg",
    "/fat_root/wallpapers/synth_wave.jpg",
    "/fat_root/wallpapers/mountain.jpg",
    "/fat_root/wallpapers/future_city.jpg",
    "/fat_root/wallpapers/neon_horizon.jpg",
    "/fat_root/wallpapers/anime_dream.jpg",
    "/fat_root/wallpapers/solar_drift.jpg",
    "/fat_root/wallpapers/cosmic_glow.jpg"
};
#define GALLERY_WP_COUNT 10

static const char *g_gallery_names[] = {
    "Aurora Peak",
    "Cyber Dusk",
    "Neon Oasis",
    "Synth Wave",
    "Mountain Vista",
    "Future City",
    "Neon Horizon",
    "Anime Dream",
    "Solar Drift",
    "Cosmic Glow"
};

struct image_viewer_state {
    char filepath[256];
    uint32_t *img_pixels;
    int img_w;
    int img_h;
    int current_wp_idx;
    bool hover_set_wp;
    bool hover_prev;
    bool hover_next;
    bool hover_back;
    int hover_card;
    bool wp_set_toast;
    bool prev_left;
};

static void iv_load_index(struct window *win, struct image_viewer_state *st, int idx) {
    if (idx < 0) idx = GALLERY_WP_COUNT - 1;
    if (idx >= GALLERY_WP_COUNT) idx = 0;

    if (st->img_pixels) {
        kfree(st->img_pixels);
        st->img_pixels = NULL;
    }

    st->current_wp_idx = idx;
    strncpy(st->filepath, g_gallery_wallpapers[idx], sizeof(st->filepath) - 1);
    st->img_pixels = gfx_load_image(st->filepath, &st->img_w, &st->img_h);
    st->wp_set_toast = false;

    char new_title[128];
    snprintf(new_title, sizeof(new_title), "Gallery - %s", g_gallery_names[idx]);
    strncpy(win->title, new_title, 63);
    win->title[63] = '\0';
    win->needs_redraw = true;
}

static void iv_on_draw(struct window *win) {
    struct image_viewer_state *st = (struct image_viewer_state *)win->user_data;
    if (!st) return;

    fb_set_render_target(win->content_buffer, win->width, win->height, win->width * 4);
    fb_fill_rect(0, 0, win->width, win->height, 0xFF0B1017);

    // MODE 1: Built-in Wallpaper Showcase Grid (when no image is loaded)
    if (!st->img_pixels) {
        // Header
        gfx_draw_glass_panel(0, 0, win->width, 56, 0, 0xFF121B26, 0xFF2A3A4C, 240);
        fb_draw_string_transparent(20, 16, "Zarqaa OS - Wallpaper & Media Gallery", 0xFF00E5FF);
        fb_draw_string_transparent(20, 34, "Select an image to preview and set as your system desktop wallpaper", 0xFF8098B3);

        // Grid of wallpapers (2 rows of 5 cards)
        int cols = 5;
        int card_gap = 12;
        int grid_x = 16;
        int grid_y = 70;
        int card_w = (win->width - 32 - (cols - 1) * card_gap) / cols;
        int card_h = (win->height - grid_y - 20) / 2;

        for (int i = 0; i < GALLERY_WP_COUNT; i++) {
            int col = i % cols;
            int row = i / cols;
            int cx = grid_x + col * (card_w + card_gap);
            int cy = grid_y + row * (card_h + card_gap);

            bool is_hover = (st->hover_card == i);

            // Card background
            color_t bg = is_hover ? 0xFF1E324A : 0xFF121D2C;
            gfx_draw_rounded_rect_filled(cx, cy, card_w, card_h, 10, bg);
            gfx_draw_rounded_rect(cx, cy, card_w, card_h, 10, is_hover ? 0xFF00E5FF : 0xFF26384E);

            // Thumbnail placeholder / preview box
            int th_h = card_h - 48;
            gfx_draw_rounded_rect_filled(cx + 6, cy + 6, card_w - 12, th_h, 6, is_hover ? 0xFF0F4C81 : 0xFF0A1F38);

            // Decorative wallpaper icon/accent inside preview box
            fb_draw_string_transparent(cx + 12, cy + th_h / 2, "[ Wallpaper ]", is_hover ? 0xFF38BDF8 : 0xFF475569);

            // Title & badge
            fb_draw_string_transparent(cx + 8, cy + th_h + 10, g_gallery_names[i], is_hover ? 0xFFFFFFFF : 0xFFCBD5E1);
            fb_draw_string_transparent(cx + 8, cy + th_h + 26, "1920x1080 JPEG", 0xFF64748B);
        }

        fb_reset_render_target();
        return;
    }

    // MODE 2: Single Image Viewer with Full Toolbar
    int tb_h = 42;
    gfx_draw_glass_panel(0, 0, win->width, tb_h, 0, 0xFF121B26, 0xFF2A3A4C, 240);

    // [ < Back ] button
    gfx_draw_rounded_rect_filled(12, 8, 86, 26, 6, st->hover_back ? 0xFF2A3D54 : 0xFF1A2636);
    fb_draw_string_transparent(22, 14, "< Gallery", 0xFFE2E8F0);

    // [ < Prev ] and [ Next > ] buttons
    gfx_draw_rounded_rect_filled(108, 8, 70, 26, 6, st->hover_prev ? 0xFF2A3D54 : 0xFF1A2636);
    fb_draw_string_transparent(118, 14, "< Prev", 0xFFE2E8F0);

    gfx_draw_rounded_rect_filled(186, 8, 70, 26, 6, st->hover_next ? 0xFF2A3D54 : 0xFF1A2636);
    fb_draw_string_transparent(196, 14, "Next >", 0xFFE2E8F0);

    // Image resolution badge
    char dim_str[64];
    snprintf(dim_str, sizeof(dim_str), "%d x %d px", st->img_w, st->img_h);
    fb_draw_string_transparent(272, 14, dim_str, 0xFF8098B3);

    // [ Set as Wallpaper ] Button
    int btn_w = 170;
    int btn_h = 28;
    int btn_x = win->width - btn_w - 14;
    int btn_y = 7;

    color_t btn_bg = st->wp_set_toast ? 0xFF15803D : (st->hover_set_wp ? 0xFF0E7490 : 0xFF0284C7);
    color_t btn_fg = st->wp_set_toast ? 0xFF86EFAC : 0xFFFFFFFF;

    gfx_draw_rounded_rect_filled(btn_x, btn_y, btn_w, btn_h, 6, btn_bg);
    const char *btn_text = st->wp_set_toast ? "[ Applied Wallpaper! ]" : "[ Set as Wallpaper ]";
    fb_draw_string_transparent(btn_x + 12, btn_y + 8, btn_text, btn_fg);

    // Viewport area for the image
    int view_y = tb_h + 10;
    int view_h = win->height - view_y - 10;
    int view_w = win->width - 20;
    if (view_h <= 0 || view_w <= 0) {
        fb_reset_render_target();
        return;
    }

    // Aspect-ratio scaling
    int scale_x = (view_w * 1000) / st->img_w;
    int scale_y = (view_h * 1000) / st->img_h;
    int scale = (scale_x < scale_y) ? scale_x : scale_y;
    if (scale > 1000) scale = 1000;

    int draw_w = (st->img_w * scale) / 1000;
    int draw_h = (st->img_h * scale) / 1000;
    if (draw_w <= 0) draw_w = 1;
    if (draw_h <= 0) draw_h = 1;

    int offset_x = (win->width - draw_w) / 2;
    int offset_y = view_y + (view_h - draw_h) / 2;

    // Draw the image pixels
    for (int y = 0; y < draw_h; y++) {
        int src_y = (y * st->img_h) / draw_h;
        for (int x = 0; x < draw_w; x++) {
            int src_x = (x * st->img_w) / draw_w;
            uint32_t color = st->img_pixels[src_y * st->img_w + src_x];
            uint8_t a = (color >> 24) & 0xFF;
            if (a == 255) {
                fb_putpixel(offset_x + x, offset_y + y, color);
            } else if (a > 0) {
                color_t bg = fb_getpixel(offset_x + x, offset_y + y);
                uint32_t r = ((color >> 16) & 0xFF) * a / 255 + ((bg >> 16) & 0xFF) * (255 - a) / 255;
                uint32_t g = ((color >> 8) & 0xFF) * a / 255 + ((bg >> 8) & 0xFF) * (255 - a) / 255;
                uint32_t b = (color & 0xFF) * a / 255 + (bg & 0xFF) * (255 - a) / 255;
                fb_putpixel(offset_x + x, offset_y + y, 0xFF000000 | (r << 16) | (g << 8) | b);
            }
        }
    }

    fb_reset_render_target();
}

static void iv_on_mouse(struct window *win, int mx, int my, bool left, bool right) {
    (void)right;
    struct image_viewer_state *st = (struct image_viewer_state *)win->user_data;
    if (!st) return;

    bool needs_redraw = false;

    // GRID MODE MOUSE HANDLING
    if (!st->img_pixels) {
        int cols = 5;
        int card_gap = 12;
        int grid_x = 16;
        int grid_y = 70;
        int card_w = (win->width - 32 - (cols - 1) * card_gap) / cols;
        int card_h = (win->height - grid_y - 20) / 2;

        int new_hover = -1;
        for (int i = 0; i < GALLERY_WP_COUNT; i++) {
            int col = i % cols;
            int row = i / cols;
            int cx = grid_x + col * (card_w + card_gap);
            int cy = grid_y + row * (card_h + card_gap);
            if (mx >= cx && mx < cx + card_w && my >= cy && my < cy + card_h) {
                new_hover = i;
                break;
            }
        }

        if (new_hover != st->hover_card) {
            st->hover_card = new_hover;
            needs_redraw = true;
        }

        if (left && !st->prev_left && st->hover_card >= 0) {
            iv_load_index(win, st, st->hover_card);
            needs_redraw = true;
        }

        st->prev_left = left;
        if (needs_redraw) win->needs_redraw = true;
        return;
    }

    // IMAGE VIEW MODE MOUSE HANDLING
    int btn_w = 170;
    int btn_h = 28;
    int btn_x = win->width - btn_w - 14;
    int btn_y = 7;

    bool hover_back = (mx >= 12 && mx <= 98 && my >= 8 && my <= 34);
    bool hover_prev = (mx >= 108 && mx <= 178 && my >= 8 && my <= 34);
    bool hover_next = (mx >= 186 && mx <= 256 && my >= 8 && my <= 34);
    bool hover_wp = (mx >= btn_x && mx <= btn_x + btn_w && my >= btn_y && my <= btn_y + btn_h);

    if (st->hover_back != hover_back || st->hover_prev != hover_prev ||
        st->hover_next != hover_next || st->hover_set_wp != hover_wp) {
        st->hover_back = hover_back;
        st->hover_prev = hover_prev;
        st->hover_next = hover_next;
        st->hover_set_wp = hover_wp;
        needs_redraw = true;
    }

    if (left && !st->prev_left) {
        if (hover_back) {
            if (st->img_pixels) {
                kfree(st->img_pixels);
                st->img_pixels = NULL;
            }
            strncpy(win->title, "Zarqaa Gallery", 63);
            needs_redraw = true;
        } else if (hover_prev) {
            iv_load_index(win, st, st->current_wp_idx - 1);
            needs_redraw = true;
        } else if (hover_next) {
            iv_load_index(win, st, st->current_wp_idx + 1);
            needs_redraw = true;
        } else if (hover_wp) {
            iv_set_wallpaper(st->img_pixels, st->img_w, st->img_h);
            st->wp_set_toast = true;
            needs_redraw = true;
        }
    }

    st->prev_left = left;
    if (needs_redraw) win->needs_redraw = true;
}

static void iv_on_key(struct window *win, char key, uint8_t scancode) {
    struct image_viewer_state *st = (struct image_viewer_state *)win->user_data;
    if (!st) return;

    if (st->img_pixels) {
        if (scancode == 0x4B) { // Left arrow -> Prev
            iv_load_index(win, st, st->current_wp_idx - 1);
        } else if (scancode == 0x4D) { // Right arrow -> Next
            iv_load_index(win, st, st->current_wp_idx + 1);
        } else if (scancode == 0x01) { // Escape -> Back to grid
            kfree(st->img_pixels);
            st->img_pixels = NULL;
            strncpy(win->title, "Zarqaa Gallery", 63);
            win->needs_redraw = true;
        }
    }
}

static void iv_on_close(struct window *win) {
    if (win && win->user_data) {
        struct image_viewer_state *st = (struct image_viewer_state *)win->user_data;
        if (st->img_pixels) {
            kfree(st->img_pixels);
            st->img_pixels = NULL;
        }
        kfree(win->user_data);
        win->user_data = NULL;
    }
}

struct window *image_viewer_open_file(const char *path) {
    int w = 820;
    int h = 540;
    if (fb_get_width() < 820) w = fb_get_width() - 40;
    if (fb_get_height() < 540) h = fb_get_height() - 40;

    struct window *win = wm_create_window("Zarqaa Gallery", 
                                          (fb_get_width() - w) / 2, 
                                          (fb_get_height() - h) / 2, 
                                          w, h);
    if (!win) return NULL;
    
    struct image_viewer_state *st = kcalloc(1, sizeof(struct image_viewer_state));
    st->hover_card = -1;

    if (path && path[0] != '\0') {
        strncpy(st->filepath, path, sizeof(st->filepath) - 1);
        st->img_pixels = gfx_load_image(path, &st->img_w, &st->img_h);
        if (st->img_pixels) {
            char new_title[128] = "Gallery - ";
            const char *filename = strrchr(path, '/');
            if (filename) filename++;
            else filename = path;
            strncat(new_title, filename, 64);
            strncpy(win->title, new_title, 63);
        }
    }

    win->user_data = st;
    win->on_draw = iv_on_draw;
    win->on_mouse = iv_on_mouse;
    win->on_key = iv_on_key;
    win->on_close = iv_on_close;
    win->needs_redraw = true;
    return win;
}

struct window *image_viewer_open(void) {
    return image_viewer_open_file(NULL);
}
