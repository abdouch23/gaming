#include "zapps.h"
#include "filesystem/vfs.h"

#define CANVAS_W 1000
#define CANVAS_H 560
typedef struct {
    uint32_t *canvas; uint32_t color; int brush; bool eraser; bool drawing;
    int last_x; int last_y; char status[100];
} paint_state;

static const uint32_t palette[] = {0xFF18202C,0xFFF4F6FB,0xFF6C9CFF,0xFF54D6B0,0xFFFFD166,0xFFFF7185,0xFFB48CFF,0xFFFF965C};

static void paint_pixel(paint_state *p, int x, int y) {
    if (x < 0 || y < 0 || x >= CANVAS_W || y >= CANVAS_H) return;
    uint32_t color = p->eraser ? 0xFFFFFFFFU : p->color;
    int r = p->brush;
    for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++)
        if (dx * dx + dy * dy <= r * r && x + dx >= 0 && x + dx < CANVAS_W && y + dy >= 0 && y + dy < CANVAS_H)
            p->canvas[(y + dy) * CANVAS_W + x + dx] = color;
}

static void paint_line(paint_state *p, int x0, int y0, int x1, int y1) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, sx = x0 < x1 ? 1 : -1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        paint_pixel(p, x0, y0); if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void paint_save(paint_state *p) {
    vfs_node_t *dir = vfs_resolve_path("/documents");
    if (!dir) { za_copy_text(p->status, sizeof(p->status), "Open /documents first"); return; }
    vfs_node_t *file = vfs_open("/documents/artwork.ppm");
    if (!file) file = vfs_create_file(dir, "artwork.ppm", CANVAS_W * CANVAS_H * 3 + 32);
    if (!file) { za_copy_text(p->status, sizeof(p->status), "Could not create artwork.ppm"); return; }
    char header[40]; int n = snprintf(header, sizeof(header), "P6\n%d %d\n255\n", CANVAS_W, CANVAS_H);
    vfs_write_at(file, header, n, 0);
    uint8_t *row = kmalloc(CANVAS_W * 3);
    if (!row) return;
    for (int y = 0; y < CANVAS_H; y++) {
        for (int x = 0; x < CANVAS_W; x++) {
            uint32_t c = p->canvas[y * CANVAS_W + x];
            row[x * 3] = c >> 16; row[x * 3 + 1] = c >> 8; row[x * 3 + 2] = c;
        }
        vfs_write_at(file, row, CANVAS_W * 3, n + y * CANVAS_W * 3);
    }
    kfree(row); za_copy_text(p->status, sizeof(p->status), "Saved /documents/artwork.ppm");
}

static void paint_mouse(zr_window_t *win, int mx, int my, bool left, bool right) {
    (void)right; paint_state *p = wm_get_app_data(win);
    if (left && my >= 88 && my < 128) {
        if (za_hit(mx, my, 20, 88, 80, 36)) p->eraser = false;
        else if (za_hit(mx, my, 108, 88, 90, 36)) p->eraser = true;
        else if (za_hit(mx, my, 206, 88, 80, 36)) { for (int i = 0; i < CANVAS_W * CANVAS_H; i++) p->canvas[i] = 0xFFFFFFFFU; }
        else if (za_hit(mx, my, 294, 88, 80, 36)) paint_save(p);
        else if (mx >= 402 && mx < 402 + 8 * 38) {
            int index = (mx - 402) / 38; if (index < 8) { p->color = palette[index]; p->eraser = false; }
        } else if (my >= 140 && my < 178 && mx >= 402) p->brush = 2 + ((mx - 402) / 70) * 3;
        p->drawing = false; wm_invalidate_rect(win, 0, 0, 0, 0); return;
    }
    int x = mx - 20, y = my - 194;
    if (left && x >= 0 && y >= 0 && x < CANVAS_W && y < CANVAS_H) {
        if (p->drawing) paint_line(p, p->last_x, p->last_y, x, y); else paint_pixel(p, x, y);
        p->drawing = true; p->last_x = x; p->last_y = y;
        wm_invalidate_rect(win, mx - p->brush - 2, my - p->brush - 2, p->brush * 2 + 4, p->brush * 2 + 4);
    } else p->drawing = false;
}

static void paint_draw(zr_window_t *win) {
    paint_state *p = wm_get_app_data(win);
    za_ui ui; za_begin(&ui, win);
    za_header(&ui, "Paint", "A focused canvas with pressure-free, precise strokes");
    za_button(&ui, 20, 88, 80, 36, "Brush", !p->eraser);
    za_button(&ui, 108, 88, 90, 36, "Eraser", p->eraser);
    za_button(&ui, 206, 88, 80, 36, "Clear", false);
    za_button(&ui, 294, 88, 80, 36, "Save", false);
    for (int i = 0; i < 8; i++) za_rect(&ui, 402 + i * 38, 91, 28, 28, palette[i]);
    for (int i = 0; i < 4; i++) za_button(&ui, 402 + i * 70, 140, 58, 32, i == 0 ? "Fine" : i == 1 ? "Med" : i == 2 ? "Bold" : "Wide", p->brush == 2 + i * 3);
    za_rect(&ui, 16, 190, CANVAS_W + 8, CANVAS_H + 8, ZA_LINE);
    for (int y = 0; y < CANVAS_H && y + 194 < win->height; y++) {
        uint32_t *dst = win->content_buffer + (y + 194) * win->width + 20;
        memcpy(dst, p->canvas + y * CANVAS_W, (win->width - 20 < CANVAS_W ? win->width - 20 : CANVAS_W) * 4);
    }
    za_text(&ui, 22, win->height - 23, p->status[0] ? p->status : "Drag to draw  •  PPM export", ZA_MUTED, 11);
}

static void paint_close(zr_window_t *win) { paint_state *p = wm_get_app_data(win); if (p) { kfree(p->canvas); kfree(p); } }

void launch_paint(void) {
    paint_state *p = zapps_alloc(sizeof(*p)); if (!p) return;
    p->canvas = kmalloc(CANVAS_W * CANVAS_H * 4);
    if (!p->canvas) { kfree(p); return; }
    for (int i = 0; i < CANVAS_W * CANVAS_H; i++) p->canvas[i] = 0xFFFFFFFFU;
    p->color = palette[0]; p->brush = 5;
    zr_window_t *win = za_window("Paint", 65, 50, 1040, 790, p);
    if (!win) { kfree(p->canvas); kfree(p); return; }
    win->on_draw = paint_draw; win->on_mouse = paint_mouse; win->on_close = paint_close;
}
