#include "zapps.h"

extern uint32_t *gfx_load_image(const char *path, int *out_w, int *out_h);
typedef struct { uint32_t *pixels; int iw, ih; char path[256]; char status[100]; } viewer_state;
static char g_view_path[256];

static void viewer_load(viewer_state *v, const char *path) {
    if (v->pixels) { kfree(v->pixels); v->pixels = NULL; }
    za_copy_text(v->path, sizeof(v->path), path);
    v->pixels = gfx_load_image(path, &v->iw, &v->ih);
    if (v->pixels) snprintf(v->status, sizeof(v->status), "%d × %d", v->iw, v->ih);
    else za_copy_text(v->status, sizeof(v->status), "Image could not be decoded");
}

static void viewer_draw(zr_window_t *win) {
    viewer_state *v = wm_get_app_data(win);
    za_ui ui; za_begin(&ui, win);
    za_header(&ui, "Viewer", "Images, fitted cleanly to the available space");
    za_text(&ui, 24, 88, v->path, ZA_MUTED, 12);
    if (!v->pixels) { za_empty(&ui, "No image", "Open an image from Files."); return; }
    int aw = win->width - 48, ah = win->height - 154;
    int scale_x = aw * 1024 / v->iw, scale_y = ah * 1024 / v->ih;
    int scale = scale_x < scale_y ? scale_x : scale_y; if (scale > 1024) scale = 1024;
    int w = v->iw * scale / 1024, h = v->ih * scale / 1024;
    int x = (win->width - w) / 2, y = 122 + (ah - h) / 2;
    za_rect(&ui, x - 8, y - 8, w + 16, h + 16, ZA_PANEL);
    graphics_set_clip(&ui.ctx, x, y, w, h);
    for (int row = 0; row < h; row++) {
        const uint32_t *src = v->pixels + (row * v->ih / h) * v->iw;
        uint32_t *dst = win->content_buffer + (y + row) * win->width + x;
        for (int col = 0; col < w; col++) dst[col] = src[col * v->iw / w];
    }
    graphics_set_clip(&ui.ctx, 0, 0, win->width, win->height);
    za_text(&ui, 24, win->height - 22, v->status, ZA_MUTED, 11);
}

static void viewer_close(zr_window_t *win) { viewer_state *v = wm_get_app_data(win); if (v) { if (v->pixels) kfree(v->pixels); kfree(v); } }

void launch_image_viewer(void) {
    viewer_state *v = kzalloc(sizeof(*v)); if (!v) return;
    const char *path = g_view_path[0] ? g_view_path : "/fat_root/wallpapers/aurora_peak.jpg";
    g_view_path[0] = 0; viewer_load(v, path);
    zr_window_t *win = za_window("Viewer", 115, 70, 900, 610, v);
    if (!win) { if (v->pixels) kfree(v->pixels); kfree(v); return; }
    win->on_draw = viewer_draw; win->on_close = viewer_close;
}

void image_viewer_load_path(const char *path) { za_copy_text(g_view_path, sizeof(g_view_path), path); }
