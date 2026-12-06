#include "zapps.h"
#include "desktop/app_host.h"

void za_copy_text(char *dst, size_t size, const char *src) {
    if (!dst || !size) return;
    size_t n = 0;
    if (src) while (src[n] && n + 1 < size) { dst[n] = src[n]; n++; }
    dst[n] = 0;
}

void za_begin(za_ui *ui, zr_window_t *win) {
    ui->win = win;
    ui->width = win->width;
    ui->height = win->height;
    graphics_init(&ui->ctx, win->content_buffer, win->width, win->height);
    graphics_set_clip(&ui->ctx, 0, 0, win->width, win->height);
    graphics_draw_rect(&ui->ctx, 0, 0, win->width, win->height, ZA_BG);
}

void za_rect(za_ui *ui, int x, int y, int w, int h, uint32_t color) {
    if (w > 0 && h > 0) graphics_draw_rect(&ui->ctx, x, y, w, h, color);
}

void za_text(za_ui *ui, int x, int y, const char *text, uint32_t color, int size) {
    if (text) graphics_draw_string(&ui->ctx, x, y, text, color, get_builtin_font(), size);
}

void za_button(za_ui *ui, int x, int y, int w, int h, const char *text, bool active) {
    za_rect(ui, x, y, w, h, active ? ZA_ACCENT : ZA_RAISED);
    int size = h >= 36 ? 14 : 12;
    int tw = text ? (int)strlen(text) * size / 2 : 0;
    za_text(ui, x + (w - tw) / 2, y + (h - size) / 2, text,
            active ? 0xFF0D1830U : ZA_TEXT, size);
}

void za_header(za_ui *ui, const char *title, const char *subtitle) {
    za_rect(ui, 0, 0, ui->width, 72, ZA_PANEL);
    za_rect(ui, 0, 71, ui->width, 1, ZA_LINE);
    za_text(ui, 24, 15, title, ZA_TEXT, 22);
    za_text(ui, 24, 46, subtitle, ZA_MUTED, 12);
}

void za_empty(za_ui *ui, const char *title, const char *detail) {
    int x = ui->width / 2 - (int)strlen(title) * 5;
    za_text(ui, x, ui->height / 2 - 20, title, ZA_TEXT, 20);
    za_text(ui, 28, ui->height / 2 + 18, detail, ZA_MUTED, 13);
}

bool za_hit(int mx, int my, int x, int y, int w, int h) {
    return mx >= x && my >= y && mx < x + w && my < y + h;
}

zr_window_t *za_window(const char *title, int x, int y, int w, int h, void *state) {
    zr_window_t *win = wm_create_window(title, x, y, w, h);
    if (!win) return NULL;
    wm_set_app_data(win, state);
    app_host_set_draw_begin(win, NULL);
    return win;
}
